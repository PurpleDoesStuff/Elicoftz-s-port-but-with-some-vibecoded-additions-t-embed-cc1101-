#include <furi.h>
#include <furi_hal.h>
#include <flipper.h>
#include <applications.h>
#include <momentum/momentum.h>
#include <toolbox/name_generator.h>
#include <asset_installer.h>
#include <notification/notification.h>

#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_rom_uart.h>
#include <esp_ota_ops.h>
#include <stdint.h>

static const char* TAG = "Main";

static bool service_stack_is_psram_safe(const char* appid) {
    if(!appid) return false;

    /* These event/render services never initiate flash or NVS writes from
     * their own tasks. Their 16 KiB of stacks needlessly occupied the scarce
     * internal heap needed by BLE, WiFi SoftAP, and foreground apps. */
    return strcmp(appid, "input") == 0 || strcmp(appid, "gui") == 0 ||
           strcmp(appid, "dialogs") == 0;
}

static void log_internal_registry(
    const char* label,
    const FlipperInternalApplication* apps,
    size_t count) {
    if(count == 0) {
        ESP_LOGI(TAG, "%s: none", label);
        return;
    }

    for(size_t i = 0; i < count; ++i) {
        ESP_LOGI(
            TAG,
            "%s[%u]: appid=%s name=%s stack=%lu",
            label,
            (unsigned)i,
            apps[i].appid ? apps[i].appid : "(null)",
            apps[i].name ? apps[i].name : "(null)",
            (unsigned long)apps[i].stack_size);
    }
}

static void log_external_registry(
    const char* label,
    const FlipperExternalApplication* apps,
    size_t count) {
    if(count == 0) {
        ESP_LOGI(TAG, "%s: none", label);
        return;
    }

    for(size_t i = 0; i < count; ++i) {
        ESP_LOGI(
            TAG,
            "%s[%u]: name=%s launch=%s",
            label,
            (unsigned)i,
            apps[i].name ? apps[i].name : "(null)",
            apps[i].path ? apps[i].path : "(null)");
    }
}

static bool registry_contains_appid(
    const FlipperInternalApplication* apps,
    size_t count,
    const char* appid) {
    for(size_t i = 0; i < count; ++i) {
        if(apps[i].appid && strcmp(apps[i].appid, appid) == 0) {
            return true;
        }
    }

    return false;
}

static bool registry_contains_launch(
    const FlipperExternalApplication* apps,
    size_t count,
    const char* launch) {
    for(size_t i = 0; i < count; ++i) {
        if(apps[i].path && strcmp(apps[i].path, launch) == 0) {
            return true;
        }
    }

    return false;
}

static void log_registry_snapshot(void) {
    ESP_LOGI(
        TAG,
        "Registry counts: services=%u startup=%u apps=%u settings=%u extsettings=%u external=%u internal_external=%u system=%u debug=%u",
        (unsigned)FLIPPER_SERVICES_COUNT,
        (unsigned)FLIPPER_ON_SYSTEM_START_COUNT,
        (unsigned)FLIPPER_APPS_COUNT,
        (unsigned)FLIPPER_SETTINGS_APPS_COUNT,
        (unsigned)FLIPPER_EXTSETTINGS_APPS_COUNT,
        (unsigned)FLIPPER_EXTERNAL_APPS_COUNT,
        (unsigned)FLIPPER_INTERNAL_EXTERNAL_APPS_COUNT,
        (unsigned)FLIPPER_SYSTEM_APPS_COUNT,
        (unsigned)FLIPPER_DEBUG_APPS_COUNT);

    log_internal_registry("service", FLIPPER_SERVICES, FLIPPER_SERVICES_COUNT);
    log_internal_registry("settings", FLIPPER_SETTINGS_APPS, FLIPPER_SETTINGS_APPS_COUNT);
    log_external_registry("extsettings", FLIPPER_EXTSETTINGS_APPS, FLIPPER_EXTSETTINGS_APPS_COUNT);

    if(!registry_contains_appid(FLIPPER_SERVICES, FLIPPER_SERVICES_COUNT, "bt")) {
        ESP_LOGW(TAG, "Bluetooth service appid 'bt' is not present in FLIPPER_SERVICES");
    }

    if(!registry_contains_appid(FLIPPER_SETTINGS_APPS, FLIPPER_SETTINGS_APPS_COUNT, "bt_settings") &&
       !registry_contains_launch(
           FLIPPER_EXTSETTINGS_APPS, FLIPPER_EXTSETTINGS_APPS_COUNT, "bt_settings")) {
        ESP_LOGW(
            TAG,
            "Bluetooth settings app 'bt_settings' is not present in settings or extsettings registry");
    }
}

static void furi_log_esp_callback(const uint8_t* data, size_t size, void* context) {
    (void)context;
    for(size_t i = 0; i < size; ++i) {
        esp_rom_output_putc((char)data[i]);
    }
}

/* Heap health monitor: this port's internal DRAM is shared by WiFi, BT, and
 * every service/app that still needs an internal-RAM stack (flash/NVS writes
 * can't run from a PSRAM stack, see furi_thread_alloc_ex_psram's own doc
 * comment), while PSRAM soaks up almost everything else (see
 * sdkconfig.defaults.esp32s3's CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=256 and
 * friends). That leaves internal DRAM exhaustion/fragmentation as the most
 * likely single cause of an unexplained crash on this board -- a failed
 * internal allocation deep inside a WiFi/BT driver call usually doesn't
 * surface as a clean error, it surfaces as a hard-to-reproduce Guru
 * Meditation crash with no obvious culprit in whatever app happened to be
 * open at the time.
 *
 * This doesn't prevent that crash by itself -- it exists so the serial log
 * leading up to one actually says "internal RAM was critically low" instead
 * of leaving a bare backtrace to guess from. */
#define HEAP_MONITOR_INTERVAL_MS 5000
#define HEAP_MONITOR_INTERNAL_LOW_BYTES (24 * 1024)
#define HEAP_MONITOR_INTERNAL_FRAG_BYTES (8 * 1024)
#define HEAP_MONITOR_DROP_BYTES (16 * 1024)

static int32_t heap_monitor_task(void* context) {
    UNUSED(context);
    size_t last_internal_free = SIZE_MAX;

    while(true) {
        size_t internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        size_t internal_largest =
            heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        size_t spiram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

        bool low = internal_free < HEAP_MONITOR_INTERNAL_LOW_BYTES;
        bool fragmented = !low && internal_largest < HEAP_MONITOR_INTERNAL_FRAG_BYTES;

        if(low || fragmented) {
            ESP_LOGW(
                TAG,
                "Internal RAM %s: free=%u largest_block=%u (spiram_free=%u) -- a crash "
                "around now is likely memory pressure, not a bug in whatever app is open",
                low ? "LOW" : "FRAGMENTED",
                (unsigned)internal_free,
                (unsigned)internal_largest,
                (unsigned)spiram_free);
        } else if(
            last_internal_free != SIZE_MAX &&
            last_internal_free > internal_free &&
            (last_internal_free - internal_free) > HEAP_MONITOR_DROP_BYTES) {
            // A sudden big drop between polls is worth a note even while still
            // above the hard threshold -- it's often the leak/burst that the
            // "LOW"/"FRAGMENTED" warning above only catches a few polls later.
            ESP_LOGI(
                TAG,
                "Internal RAM dropped %u -> %u (largest_block=%u, spiram_free=%u)",
                (unsigned)last_internal_free,
                (unsigned)internal_free,
                (unsigned)internal_largest,
                (unsigned)spiram_free);
        }

        last_internal_free = internal_free;
        furi_delay_ms(HEAP_MONITOR_INTERVAL_MS);
    }

    return 0;
}

/* Runs for the lifetime of the firmware, same pattern as furi_background()
 * itself -- never joined or freed. Its own stack lives in PSRAM
 * (furi_thread_alloc_ex_psram): this task only reads heap stats and logs
 * over UART, it never touches flash/NVS, so it's safe there and costs the
 * scarce internal heap nothing. */
static void heap_monitor_start(void) {
    FuriThread* thread = furi_thread_alloc_ex_psram("HeapMonitor", 2048, heap_monitor_task, NULL);
    furi_thread_set_appid(thread, "heap_monitor");
    furi_thread_start(thread);
}

void app_main(void) {
    ESP_LOGI(TAG, "Starting Furi Core on ESP32...");

    // ESP-IDF: Scheduler is already running!
    furi_init();

    // Register ESP32 log handler
    FuriLogHandler log_handler = {
        .callback = furi_log_esp_callback,
        .context = NULL,
    };
    furi_log_add_handler(log_handler);

    // Services can read momentum_settings before storage is up and the file is
    // loaded below, so give it its defaults before any of them start.
    momentum_settings_set_defaults(&momentum_settings);

    furi_hal_init_early();
    furi_hal_init();
    flipper_init();
    log_registry_snapshot();

    for(size_t i = 0; i < FLIPPER_SERVICES_COUNT; i++) {
        FuriThread* thread;
        if(service_stack_is_psram_safe(FLIPPER_SERVICES[i].appid)) {
            thread = furi_thread_alloc_service_psram(
                FLIPPER_SERVICES[i].name,
                FLIPPER_SERVICES[i].stack_size,
                FLIPPER_SERVICES[i].app,
                NULL);
        } else {
            thread = furi_thread_alloc_service(
                FLIPPER_SERVICES[i].name,
                FLIPPER_SERVICES[i].stack_size,
                FLIPPER_SERVICES[i].app,
                NULL);
        }
        furi_thread_set_appid(thread, FLIPPER_SERVICES[i].appid);
        furi_thread_start(thread);

        if(FLIPPER_SERVICES[i].appid &&
           strcmp(FLIPPER_SERVICES[i].appid, RECORD_STORAGE) == 0) {
            // Release images carry the SD content this port adds in an `assets`
            // partition. Install it before anything reads the card, so a fresh
            // card is complete by the time settings and asset packs load.
            // No-op on personal builds, which have no such partition.
            asset_installer_run();
            // Storage publishes its record after GUI-backed SD status setup. Opening the
            // record here waits for that point and loads settings before desktop starts.
            momentum_settings_load();
            name_generator_set_prefix_after(momentum_settings.file_naming_prefix_after);
            // furi_hal_rtc_init() (called from furi_hal_init() above, before this loop
            // even starts) already tried to load locale settings (12h/24h, date format,
            // units, timezone) -- but at that point no service thread exists yet, so the
            // SD-backed "/int/.locale.settings" file was never actually reachable and it
            // silently fell back to defaults. Storage is guaranteed mounted by this point
            // (momentum_settings_load() just blocked on it), so redo that load now and
            // apply whatever was really saved, instead of leaving the pre-boot default
            // (24h, etc.) in place until the user changes it again this session.
            furi_hal_rtc_reload_locale();

            // Same belt-and-suspenders reload for notification settings (backlight/dim
            // timeout, LED/UI colors, night shift): notification_srv() (order=20) starts
            // and does its own first settings load well before Storage (order=40) even
            // starts, let alone finishes mounting the SD card, so it already carries its
            // own post-mount retry for this. Re-running it here too, from this
            // independently-confirmed "Storage is definitely ready" point, costs nothing
            // (idempotent) and closes out any remaining timing gap between the two.
            NotificationApp* notification = furi_record_open(RECORD_NOTIFICATION);
            notification_reload_settings(notification);
            furi_record_close(RECORD_NOTIFICATION);
            /* Do not scan and decode a complete SD asset pack on the boot
             * thread. On ESP32 this can take seconds and consumes PSRAM while
             * the desktop is still black; the same pressure makes SD FAPs
             * launch with an unreliable heap. The selected pack remains on
             * the card and can be applied by a later settings action. */
        }

        furi_delay_ms(10);
    }

    for(size_t i = 0; i < FLIPPER_ON_SYSTEM_START_COUNT; i++) {
        FLIPPER_ON_SYSTEM_START[i]();
    }

    ESP_LOGI(
        TAG,
        "All services started: internal free=%u largest=%u; entering background",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    /* Keep an OTA image in pending-verify state until Furi and all registered
     * services have started. A boot failure before this point lets the
     * bootloader select the previously working image on the next reboot. */
    if(esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        ESP_LOGI(TAG, "OTA image passed startup and is marked valid");
    }

    heap_monitor_start();

    // This blocks forever (thread scrubber)
    furi_background();
}
