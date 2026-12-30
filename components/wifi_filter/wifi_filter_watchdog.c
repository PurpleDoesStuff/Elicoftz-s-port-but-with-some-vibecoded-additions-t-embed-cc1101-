#include "wifi_filter_watchdog.h"
#include "wifi_filter_bridge.h"
#include <wlan_hal.h>

#include <esp_wifi.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <furi.h>
#include <string.h>
#include <stdio.h>

#define TAG "WifiFilterWatchdog"

#define DEAUTH_WINDOW_MS   10000
#define DEAUTH_THRESHOLD   4
#define SELF_DEAUTH_GUARD_MS 2000
#define SCAN_PERIOD_MS     20000

static bool s_running = false;
static bool s_enabled = false;
static WifiFilterWatchdogAlertCb s_cb = NULL;
static void* s_cb_ctx = NULL;

static FuriMutex* s_mutex = NULL;
static char s_alert_text[64] = {0};
static bool s_alert_active = false;

static uint32_t s_deauth_times[16];
static size_t s_deauth_count = 0;
static uint32_t s_self_deauth_until = 0;

static FuriThread* s_scan_thread = NULL;
static volatile bool s_scan_thread_stop = false;
static char s_target_ssid[33] = {0};

static uint32_t now_ms(void) {
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static void raise_alert(const char* text) {
    furi_mutex_acquire(s_mutex, FuriWaitForever);
    if(!s_alert_active) {
        s_alert_active = true;
        strncpy(s_alert_text, text, sizeof(s_alert_text) - 1);
        s_alert_text[sizeof(s_alert_text) - 1] = '\0';
        FURI_LOG_W(TAG, "ALERT: %s", s_alert_text);
    }
    furi_mutex_release(s_mutex);
    if(s_cb) s_cb(text, s_cb_ctx);
}

// ---------------------------------------------------------------------------
// Promiscuous sniffer: counts deauth/disassoc management frames impersonating
// our own AP (sent as if from our BSSID) within a sliding window.

static void promiscuous_cb(void* buf, wifi_promiscuous_pkt_type_t type) {
    if(type != WIFI_PKT_MGMT) return;
    if(now_ms() < s_self_deauth_until) return; // ignore our own intentional kicks

    const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
    const uint8_t* p = pkt->payload;
    if(pkt->rx_ctrl.sig_len < 24) return;

    uint8_t frame_type = (p[0] >> 2) & 0x3;
    uint8_t subtype = (p[0] >> 4) & 0xF;
    if(frame_type != 0) return; // not a management frame
    bool is_deauth = (subtype == 0xC);
    bool is_disassoc = (subtype == 0xA);
    if(!is_deauth && !is_disassoc) return;

    uint8_t ap_bssid[6];
    if(!wifi_filter_bridge_get_ap_bssid(ap_bssid)) return;

    const uint8_t* addr2 = &p[10]; // transmitter
    const uint8_t* addr3 = &p[16]; // BSSID
    if(memcmp(addr2, ap_bssid, 6) != 0 && memcmp(addr3, ap_bssid, 6) != 0) {
        return; // not impersonating our hotspot
    }

    uint32_t t = now_ms();
    if(s_deauth_count < 16) {
        s_deauth_times[s_deauth_count++] = t;
    } else {
        memmove(s_deauth_times, s_deauth_times + 1, 15 * sizeof(uint32_t));
        s_deauth_times[15] = t;
    }

    size_t recent = 0;
    for(size_t i = 0; i < s_deauth_count; i++) {
        if(t - s_deauth_times[i] <= DEAUTH_WINDOW_MS) recent++;
    }
    if(recent >= DEAUTH_THRESHOLD) {
        raise_alert("Deauth flood against your hotspot");
    }
}

// ---------------------------------------------------------------------------
// Periodic evil-twin scan: any nearby AP broadcasting our own hotspot's SSID
// from a different BSSID.

static int32_t scan_thread_fn(void* ctx) {
    UNUSED(ctx);

    while(!s_scan_thread_stop) {
        uint8_t our_bssid[6];
        if(s_target_ssid[0] && wifi_filter_bridge_get_ap_bssid(our_bssid)) {
            wifi_ap_record_t* records = NULL;
            uint16_t count = 0;
            if(wlan_hal_scan(&records, &count, 32) && records) {
                for(uint16_t i = 0; i < count; i++) {
                    if(strncmp(
                           (const char*)records[i].ssid, s_target_ssid, sizeof(s_target_ssid)) ==
                           0 &&
                       memcmp(records[i].bssid, our_bssid, 6) != 0) {
                        raise_alert("Possible evil twin of your hotspot nearby");
                        break;
                    }
                }
                free(records);
            }
        }
        for(int i = 0; i < SCAN_PERIOD_MS / 200 && !s_scan_thread_stop; i++) {
            furi_delay_ms(200);
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------

bool wifi_filter_watchdog_start(
    const WifiFilterConfig* cfg, WifiFilterWatchdogAlertCb cb, void* ctx) {
    if(!cfg->watchdog_enabled) return true;
    if(s_running) return true;

    if(!s_mutex) s_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    s_cb = cb;
    s_cb_ctx = ctx;
    s_alert_active = false;
    s_deauth_count = 0;
    s_self_deauth_until = 0;
    s_enabled = true;
    strncpy(s_target_ssid, cfg->hotspot_ssid, sizeof(s_target_ssid) - 1);

    wlan_hal_set_promiscuous(true, promiscuous_cb);

    s_scan_thread_stop = false;
    s_scan_thread = furi_thread_alloc_ex("WifiFilterWatch", 3072, scan_thread_fn, NULL);
    furi_thread_start(s_scan_thread);

    s_running = true;
    return true;
}

void wifi_filter_watchdog_stop(void) {
    if(!s_running) return;
    s_scan_thread_stop = true;
    if(s_scan_thread) {
        furi_thread_join(s_scan_thread);
        furi_thread_free(s_scan_thread);
        s_scan_thread = NULL;
    }
    wlan_hal_set_promiscuous(false, NULL);
    s_running = false;
    s_enabled = false;
}

bool wifi_filter_watchdog_has_alert(char* out_text, size_t out_size) {
    if(!s_mutex) return false;
    furi_mutex_acquire(s_mutex, FuriWaitForever);
    bool active = s_alert_active;
    if(active && out_text) strncpy(out_text, s_alert_text, out_size);
    furi_mutex_release(s_mutex);
    return active;
}

void wifi_filter_watchdog_clear_alert(void) {
    if(!s_mutex) return;
    furi_mutex_acquire(s_mutex, FuriWaitForever);
    s_alert_active = false;
    s_deauth_count = 0;
    furi_mutex_release(s_mutex);
}

void wifi_filter_watchdog_note_self_deauth(void) {
    s_self_deauth_until = now_ms() + SELF_DEAUTH_GUARD_MS;
}
