/**
 * RFID HAL for ESP32 — RDM6300 UART bridge
 *
 * The RDM6300 is a 125 kHz read-only module that decodes EM4100 tags
 * internally and outputs the result over UART (9600 8N1).
 *
 * Packet format (14 bytes):
 *   0x02  | 10 hex-ASCII chars (ver 2 + data 8) | 2 hex-ASCII checksum | 0x03
 *
 * This HAL reconstructs the EM4100 Manchester-encoded bit stream from the
 * decoded UART data and feeds it as (level, duration) pairs to the Flipper
 * protocol decoders via the capture callback, so the existing lfrfid worker
 * and protocol stack work unmodified.
 */

#include "furi_hal_rfid.h"
#include <furi.h>
#include <furi_hal_infrared.h>
#include <toolbox/saved_struct.h>
#include <esp_log.h>

#include BOARD_INCLUDE

#define TAG "FuriHalRfid"

#if BOARD_HAS_RFID

#include <driver/uart.h>
#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_rom_sys.h>

/* ---- RFID write/raw-read carrier (T5577/EM4305 programming) ----
 * t5577.c/em4305.c (stock, unmodified) drive a 125 kHz field directly via
 * furi_hal_rfid_tim_read_start/pause/continue/stop -- on a real Flipper this
 * is a hardware timer channel that free-runs independent of the CPU while
 * the calling thread busy-waits (even with interrupts masked) between
 * pause/continue calls to shape the on/off gaps that program the tag.
 * We reproduce that with the ESP32's LEDC PWM peripheral instead of a
 * software bit-bang thread: once configured, LEDC's own hardware counter
 * keeps oscillating the coil GPIO with no CPU/task involvement at all, so
 * it isn't affected by t5577_write()'s FURI_CRITICAL_ENTER() section the
 * way a second FreeRTOS task would be. 1-bit duty resolution is used
 * deliberately: with only two duty levels (0 and the single nonzero step),
 * that nonzero duty is exactly half the period, giving a clean 50% square
 * wave with the least constraint on which frequencies/dividers the clock
 * hardware can hit. Pause/continue just flip the duty register (a plain
 * MMIO write) between 0 (muted/gap) and 1 (oscillating/field on). */
#define RFID_CARRIER_LEDC_TIMER   LEDC_TIMER_2
#define RFID_CARRIER_LEDC_CHANNEL LEDC_CHANNEL_2
#define RFID_CARRIER_LEDC_SPEED   LEDC_LOW_SPEED_MODE
#define RFID_CARRIER_LEDC_RES     LEDC_TIMER_1_BIT
#define RFID_CARRIER_LEDC_DUTY_ON 1u /* the only nonzero value at 1-bit res == 50% */

static bool s_carrier_configured = false;
static bool s_carrier_running = false;
static gpio_num_t s_carrier_gpio = -1;

/* ---- RDM6300 protocol constants ---- */
#define RDM_BAUD        9600
#define RDM_PKT_SIZE    14
#define RDM_START       0x02
#define RDM_END         0x03
#define RDM_BUF_SIZE    256

/* ---- EM4100 timing (RF/64 at 125 kHz) ---- */
#define EM_BIT_PERIOD_US 512   /* one full bit = 512 µs */
#define EM_HALF_BIT_US   256   /* Manchester half-bit */

/* The RDM6300 only transmits tag data, so it needs an RX pin but no UART TX.
 * GPIO 43/44 are excluded because this board also assigns them to NRF24 CE/CSN. */
#define RFID_PIN_SETTINGS_PATH    "/ext/lfrfid/.rfid_pins"
#define RFID_PIN_SETTINGS_MAGIC   (0x52)
/* v2 adds coil_gpio. saved_struct_load() already rejects a mismatched
 * version and falls back to defaults (rx_gpio default, coil unset), so a
 * v1 settings file from before this just resets the (until now
 * nonexistent) coil pin rather than needing an explicit migration. */
#define RFID_PIN_SETTINGS_VERSION (2)
#define RFID_RX_GPIO_DEFAULT      1
#define RFID_MAX_SELECTABLE_GPIOS 32

typedef struct {
    uint8_t rx_gpio;
    uint8_t coil_gpio;
} RfidPinSettings;

/* ---- State ---- */
static FuriHalRfidReadCaptureCallback s_capture_cb = NULL;
static void* s_capture_ctx = NULL;
static volatile bool s_reading = false;
static FuriThread* s_reader_thread = NULL;
static uint8_t rfid_rx_gpio = RFID_RX_GPIO_DEFAULT;
static uint8_t rfid_coil_gpio = FURI_HAL_RFID_GPIO_UNSET;
static uint8_t rfid_selectable_gpio_numbers[RFID_MAX_SELECTABLE_GPIOS];
static bool rfid_settings_loaded = false;

/* ---- Emulate state ---- */
typedef struct {
    uint32_t* duration;
    uint32_t* pulse;
    size_t length;
    FuriHalRfidDMACallback callback;
    void* context;
} RfidEmulateCtx;

static volatile bool s_emulating = false;
static FuriThread* s_emulate_thread = NULL;
static RfidEmulateCtx s_emulate_ctx;

/* ---- Helpers ---- */

static bool rfid_gpio_is_selectable(uint8_t gpio) {
#ifdef BOARD_PIN_NRF24_CE
    if(gpio == BOARD_PIN_NRF24_CE) return false;
#endif
#ifdef BOARD_PIN_NRF24_CSN
    if(gpio == BOARD_PIN_NRF24_CSN) return false;
#endif

    size_t count = 0;
    const uint8_t* pins = furi_hal_infrared_selectable_gpios(&count);
    for(size_t i = 0; i < count; i++) {
        if(pins[i] == gpio) return true;
    }

    return false;
}

static void rfid_load_settings(void) {
    if(rfid_settings_loaded) return;
    rfid_settings_loaded = true;

    RfidPinSettings settings = {
        .rx_gpio = RFID_RX_GPIO_DEFAULT,
        .coil_gpio = FURI_HAL_RFID_GPIO_UNSET,
    };
    if(saved_struct_load(
           RFID_PIN_SETTINGS_PATH,
           &settings,
           sizeof(settings),
           RFID_PIN_SETTINGS_MAGIC,
           RFID_PIN_SETTINGS_VERSION)) {
        if(rfid_gpio_is_selectable(settings.rx_gpio)) {
            rfid_rx_gpio = settings.rx_gpio;
        } else {
            FURI_LOG_W(TAG, "Ignoring invalid RFID RX GPIO setting");
        }
        if(settings.coil_gpio == FURI_HAL_RFID_GPIO_UNSET ||
           rfid_gpio_is_selectable(settings.coil_gpio)) {
            rfid_coil_gpio = settings.coil_gpio;
        } else {
            FURI_LOG_W(TAG, "Ignoring invalid RFID coil GPIO setting");
        }
    }
}

static bool rfid_save_settings(void) {
    const RfidPinSettings settings = {.rx_gpio = rfid_rx_gpio, .coil_gpio = rfid_coil_gpio};
    if(!saved_struct_save(
           RFID_PIN_SETTINGS_PATH,
           &settings,
           sizeof(settings),
           RFID_PIN_SETTINGS_MAGIC,
           RFID_PIN_SETTINGS_VERSION)) {
        FURI_LOG_E(TAG, "Failed to save RFID GPIO settings");
        return false;
    }

    return true;
}

const uint8_t* furi_hal_rfid_selectable_gpios(size_t* count) {
    size_t infrared_gpio_count = 0;
    const uint8_t* infrared_gpios =
        furi_hal_infrared_selectable_gpios(&infrared_gpio_count);
    size_t selectable_count = 0;

    for(size_t i = 0; i < infrared_gpio_count; i++) {
        if(rfid_gpio_is_selectable(infrared_gpios[i]) &&
           selectable_count < RFID_MAX_SELECTABLE_GPIOS) {
            rfid_selectable_gpio_numbers[selectable_count++] = infrared_gpios[i];
        }
    }

    if(count) *count = selectable_count;
    return rfid_selectable_gpio_numbers;
}

uint8_t furi_hal_rfid_get_rx_gpio(void) {
    rfid_load_settings();
    return rfid_rx_gpio;
}

bool furi_hal_rfid_set_rx_gpio(uint8_t gpio) {
    rfid_load_settings();
    if(s_reading || !rfid_gpio_is_selectable(gpio)) return false;

    const uint8_t previous_gpio = rfid_rx_gpio;
    rfid_rx_gpio = gpio;
    if(!rfid_save_settings()) {
        rfid_rx_gpio = previous_gpio;
        return false;
    }

    return true;
}

uint8_t furi_hal_rfid_get_coil_gpio(void) {
    rfid_load_settings();
    return rfid_coil_gpio;
}

bool furi_hal_rfid_set_coil_gpio(uint8_t gpio) {
    rfid_load_settings();
    if(s_emulating) return false;
    if(gpio != FURI_HAL_RFID_GPIO_UNSET && !rfid_gpio_is_selectable(gpio)) return false;

    const uint8_t previous_gpio = rfid_coil_gpio;
    rfid_coil_gpio = gpio;
    if(!rfid_save_settings()) {
        rfid_coil_gpio = previous_gpio;
        return false;
    }

    return true;
}

bool furi_hal_rfid_is_emulate_supported(void) {
    rfid_load_settings();
    return rfid_coil_gpio != FURI_HAL_RFID_GPIO_UNSET;
}

static uint8_t hex_char_to_nibble(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    return 0xFF;
}

static bool rdm_parse_packet(const uint8_t* pkt, uint8_t* out_data, size_t out_len) {
    /* pkt[0]=0x02, pkt[1..10]=hex, pkt[11..12]=checksum hex, pkt[13]=0x03 */
    if(pkt[0] != RDM_START || pkt[13] != RDM_END) return false;
    if(out_len < 5) return false;

    uint8_t check = 0;
    for(int i = 0; i < 5; i++) {
        uint8_t hi = hex_char_to_nibble(pkt[1 + i * 2]);
        uint8_t lo = hex_char_to_nibble(pkt[2 + i * 2]);
        if(hi == 0xFF || lo == 0xFF) return false;
        out_data[i] = (hi << 4) | lo;
        check ^= out_data[i];
    }

    uint8_t chi = hex_char_to_nibble(pkt[11]);
    uint8_t clo = hex_char_to_nibble(pkt[12]);
    if(chi == 0xFF || clo == 0xFF) return false;
    uint8_t pkt_check = (chi << 4) | clo;

    return check == pkt_check;
}

/**
 * Build the 64-bit EM4100 frame from 5 decoded data bytes.
 *
 * Layout: 9 header bits (1) | 10 rows of (4 data + 1 parity) | 4 col parity | 0 stop
 */
static void em4100_build_frame(const uint8_t* data, uint8_t* frame_bits, size_t* bit_count) {
    size_t pos = 0;

    /* 9 header bits = 1 */
    for(int i = 0; i < 9; i++) frame_bits[pos++] = 1;

    /* Expand 5 bytes → 10 nibbles, each row = 4 data bits + even parity */
    uint8_t nibbles[10];
    for(int i = 0; i < 5; i++) {
        nibbles[i * 2 + 0] = (data[i] >> 4) & 0x0F;
        nibbles[i * 2 + 1] = data[i] & 0x0F;
    }

    uint8_t col_parity[4] = {0, 0, 0, 0};
    for(int row = 0; row < 10; row++) {
        uint8_t row_parity = 0;
        for(int col = 0; col < 4; col++) {
            uint8_t bit = (nibbles[row] >> (3 - col)) & 1;
            frame_bits[pos++] = bit;
            row_parity ^= bit;
            col_parity[col] ^= bit;
        }
        frame_bits[pos++] = row_parity;
    }

    /* 4 column parity bits */
    for(int col = 0; col < 4; col++) {
        frame_bits[pos++] = col_parity[col];
    }

    /* Stop bit = 0 */
    frame_bits[pos++] = 0;

    *bit_count = pos; /* should be 64 */
}

/**
 * Feed one EM4100 frame worth of Manchester-encoded edges to the capture
 * callback, mimicking what a real comparator + timer would produce.
 *
 * Manchester convention (as Flipper decoders expect):
 *   bit 1 → first half HIGH, second half LOW
 *   bit 0 → first half LOW,  second half HIGH
 *
 * We merge consecutive same-level half-bits to produce realistic edge
 * timing (short = 256 µs, long = 512 µs).
 */
static void em4100_feed_manchester(
    const uint8_t* frame_bits,
    size_t bit_count,
    FuriHalRfidReadCaptureCallback cb,
    void* ctx) {
    if(!cb) return;

    bool current_level = true; /* start high (header bit 1 → HIGH first) */
    uint32_t accum_us = 0;

    for(size_t i = 0; i < bit_count && s_reading; i++) {
        /* Each bit has two half-bit phases */
        bool first_half = (frame_bits[i] == 1); /* 1→HIGH first, 0→LOW first */
        bool second_half = !first_half;

        /* First half-bit */
        if(first_half == current_level) {
            accum_us += EM_HALF_BIT_US;
        } else {
            cb(current_level, accum_us, ctx);
            current_level = first_half;
            accum_us = EM_HALF_BIT_US;
        }

        /* Second half-bit */
        if(second_half == current_level) {
            accum_us += EM_HALF_BIT_US;
        } else {
            cb(current_level, accum_us, ctx);
            current_level = second_half;
            accum_us = EM_HALF_BIT_US;
        }
    }

    /* Flush remaining */
    if(accum_us > 0 && s_reading) {
        cb(current_level, accum_us, ctx);
    }
}

/* ---- Reader thread ---- */

static int32_t rfid_reader_thread(void* arg) {
    UNUSED(arg);
    ESP_LOGI(TAG, "RFID reader thread started (UART%d, RX=%d TX=%d)",
             BOARD_RFID_UART_NUM, rfid_rx_gpio, UART_PIN_NO_CHANGE);

    esp_err_t err = uart_driver_install(BOARD_RFID_UART_NUM, RDM_BUF_SIZE, 0, 0, NULL, 0);
    if(err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to install RFID UART driver: %d", (int)err);
        return -1;
    }

    uart_config_t uart_cfg = {
        .baud_rate = RDM_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    err = uart_param_config(BOARD_RFID_UART_NUM, &uart_cfg);
    if(err == ESP_OK) {
        err = uart_set_pin(
            BOARD_RFID_UART_NUM,
            UART_PIN_NO_CHANGE,
            (gpio_num_t)rfid_rx_gpio,
            UART_PIN_NO_CHANGE,
            UART_PIN_NO_CHANGE);
    }
    if(err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure RFID UART: %d", (int)err);
        uart_driver_delete(BOARD_RFID_UART_NUM);
        return -1;
    }

    uint8_t byte_buf[RDM_PKT_SIZE];
    size_t pkt_pos = 0;

    while(s_reading) {
        uint8_t c;
        int len = uart_read_bytes(BOARD_RFID_UART_NUM, &c, 1, pdMS_TO_TICKS(50));
        if(len <= 0) continue;

        if(c == RDM_START) {
            byte_buf[0] = c;
            pkt_pos = 1;
            continue;
        }

        if(pkt_pos == 0) continue; /* waiting for start */

        byte_buf[pkt_pos++] = c;

        if(pkt_pos < RDM_PKT_SIZE) continue;

        /* Full packet received */
        pkt_pos = 0;

        uint8_t card_data[5];
        if(!rdm_parse_packet(byte_buf, card_data, sizeof(card_data))) {
            ESP_LOGW(TAG, "RDM6300 checksum mismatch");
            continue;
        }

        ESP_LOGI(TAG, "RDM6300 tag: %02X%02X%02X%02X%02X",
                 card_data[0], card_data[1], card_data[2], card_data[3], card_data[4]);

        /* Build EM4100 64-bit frame and feed as Manchester to decoder */
        uint8_t frame_bits[64];
        size_t bit_count = 0;
        em4100_build_frame(card_data, frame_bits, &bit_count);

        /* Feed the frame multiple times (real cards repeat continuously) */
        for(int rep = 0; rep < 8 && s_reading; rep++) {
            em4100_feed_manchester(frame_bits, bit_count, s_capture_cb, s_capture_ctx);
        }
    }

    uart_driver_delete(BOARD_RFID_UART_NUM);
    ESP_LOGI(TAG, "RFID reader thread stopped");
    return 0;
}

/**
 * Software emulate: bit-bangs rfid_coil_gpio to drive an external coil
 * (through a driver transistor -- this GPIO alone cannot source the current
 * a coil needs) in place of the real hardware timer+DMA a real Flipper uses.
 *
 * Mirrors that DMA's circular double-buffer behaviour exactly, since
 * lfrfid_worker_modes.c's emulate loop (stock, unmodified) is written
 * against that contract: duration[]/pulse[] is `length` entries, looped
 * forever; the callback fires with half=true once the first length/2
 * entries have been played out (so the worker can safely refill them while
 * this thread is now playing the second half) and half=false once the full
 * buffer wraps back to index 0 (so the worker can refill the second half
 * while this thread replays the first).
 *
 * duration[i]/pulse[i] are microsecond counts (one off from the real DMA's
 * raw timer-tick convention -- protocol_dict_encoder_yield()'s values are
 * microseconds everywhere else in this codebase, and the worker's `- 1`
 * adjustment is undone below). Software busy-wait timing via
 * esp_rom_delay_us() is coarser than a real hardware timer, but EM4100's
 * ~256/512us half-bit windows have enough margin for this to work.
 */
static int32_t rfid_emulate_thread(void* arg) {
    UNUSED(arg);
    const gpio_num_t coil_gpio = (gpio_num_t)rfid_coil_gpio;

    gpio_config_t io_conf = {
        .pin_bit_mask = 1ULL << coil_gpio,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);
    gpio_set_level(coil_gpio, 0);

    const size_t length = s_emulate_ctx.length;
    const size_t half = length / 2;
    size_t i = 0;

    while(s_emulating && length > 0) {
        uint32_t duration = s_emulate_ctx.duration[i] + 1; /* undo worker's -1 */
        uint32_t pulse = s_emulate_ctx.pulse[i];
        if(pulse > duration) pulse = duration;

        if(pulse > 0) {
            gpio_set_level(coil_gpio, 1);
            esp_rom_delay_us(pulse);
        }
        if(duration > pulse) {
            gpio_set_level(coil_gpio, 0);
            esp_rom_delay_us(duration - pulse);
        }

        i++;
        if(half > 0 && i == half) {
            if(s_emulate_ctx.callback) s_emulate_ctx.callback(true, s_emulate_ctx.context);
        }
        if(i >= length) {
            i = 0;
            if(s_emulate_ctx.callback) s_emulate_ctx.callback(false, s_emulate_ctx.context);
        }
    }

    gpio_set_level(coil_gpio, 0);
    return 0;
}

/* ---- HAL API ---- */

void furi_hal_rfid_init(void) {
    FURI_LOG_I(TAG, "RFID HAL initialized (RDM6300 UART reader)");
}

void furi_hal_rfid_pins_reset(void) {
    if(s_carrier_configured) {
        ledc_set_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL, 0);
        ledc_update_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL);
        gpio_set_level(s_carrier_gpio, 0);
    }
}

void furi_hal_rfid_pin_pull_release(void) {
}

void furi_hal_rfid_pin_pull_pulldown(void) {
}

/* Used only by T5577/EM4305 write (to blind-program a tag with a gapped
 * 125 kHz field) and by the raw analog read worker (which this port can't
 * use anyway, since there's no comparator/field-detect hardware -- see
 * furi_hal_rfid_is_emulate_supported()'s doc comment). Reuses the same
 * coil GPIO configured for Emulate: both need an external coil driven
 * through a transistor, wired to the same pin. */
void furi_hal_rfid_tim_read_start(float freq, float duty_cycle) {
    (void)duty_cycle; /* fixed 50% by construction, see the LEDC comment above */
    rfid_load_settings();
    if(rfid_coil_gpio == FURI_HAL_RFID_GPIO_UNSET) {
        FURI_LOG_W(
            TAG,
            "RFID write requested but no coil GPIO is configured "
            "(Settings > RFID, needs an external coil + driver transistor wired up)");
        return;
    }

    const gpio_num_t gpio = (gpio_num_t)rfid_coil_gpio;
    if(!s_carrier_configured || s_carrier_gpio != gpio) {
        const ledc_timer_config_t timer_conf = {
            .speed_mode = RFID_CARRIER_LEDC_SPEED,
            .duty_resolution = RFID_CARRIER_LEDC_RES,
            .timer_num = RFID_CARRIER_LEDC_TIMER,
            .freq_hz = (uint32_t)freq,
            .clk_cfg = LEDC_AUTO_CLK,
        };
        if(ledc_timer_config(&timer_conf) != ESP_OK) {
            FURI_LOG_E(TAG, "Failed to configure RFID carrier LEDC timer");
            return;
        }

        const ledc_channel_config_t channel_conf = {
            .gpio_num = gpio,
            .speed_mode = RFID_CARRIER_LEDC_SPEED,
            .channel = RFID_CARRIER_LEDC_CHANNEL,
            .timer_sel = RFID_CARRIER_LEDC_TIMER,
            .duty = 0,
            .hpoint = 0,
            .intr_type = LEDC_INTR_DISABLE,
        };
        if(ledc_channel_config(&channel_conf) != ESP_OK) {
            FURI_LOG_E(TAG, "Failed to configure RFID carrier LEDC channel");
            return;
        }

        s_carrier_configured = true;
        s_carrier_gpio = gpio;
    } else {
        ledc_set_freq(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_TIMER, (uint32_t)freq);
    }

    ledc_set_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL, RFID_CARRIER_LEDC_DUTY_ON);
    ledc_update_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL);
    s_carrier_running = true;
}

void furi_hal_rfid_tim_read_pause(void) {
    if(!s_carrier_running) return;
    ledc_set_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL, 0);
    ledc_update_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL);
}

void furi_hal_rfid_tim_read_continue(void) {
    if(!s_carrier_configured) return;
    ledc_set_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL, RFID_CARRIER_LEDC_DUTY_ON);
    ledc_update_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL);
}

void furi_hal_rfid_tim_read_stop(void) {
    if(!s_carrier_configured) return;
    ledc_set_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL, 0);
    ledc_update_duty(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL);
    ledc_stop(RFID_CARRIER_LEDC_SPEED, RFID_CARRIER_LEDC_CHANNEL, 0);
    s_carrier_running = false;
}

void furi_hal_rfid_tim_read_capture_start(
    FuriHalRfidReadCaptureCallback callback,
    void* context) {
    if(s_reading) return;

    rfid_load_settings();
    s_capture_cb = callback;
    s_capture_ctx = context;
    s_reading = true;

    s_reader_thread = furi_thread_alloc();
    furi_thread_set_name(s_reader_thread, "RfidRdm");
    furi_thread_set_stack_size(s_reader_thread, 4096);
    furi_thread_set_callback(s_reader_thread, rfid_reader_thread);
    furi_thread_start(s_reader_thread);
}

void furi_hal_rfid_tim_read_capture_stop(void) {
    if(!s_reading) return;

    s_reading = false;
    if(s_reader_thread) {
        furi_thread_join(s_reader_thread);
        furi_thread_free(s_reader_thread);
        s_reader_thread = NULL;
    }
    s_capture_cb = NULL;
    s_capture_ctx = NULL;
}

void furi_hal_rfid_tim_emulate_dma_start(
    uint32_t* duration,
    uint32_t* pulse,
    size_t length,
    FuriHalRfidDMACallback callback,
    void* context) {
    rfid_load_settings();
    if(rfid_coil_gpio == FURI_HAL_RFID_GPIO_UNSET) {
        FURI_LOG_W(
            TAG,
            "RFID emulate requested but no coil GPIO is configured "
            "(Settings > RFID, needs an external coil + driver transistor wired up)");
        return;
    }
    if(s_emulating) return;

    s_emulate_ctx.duration = duration;
    s_emulate_ctx.pulse = pulse;
    s_emulate_ctx.length = length;
    s_emulate_ctx.callback = callback;
    s_emulate_ctx.context = context;
    s_emulating = true;

    s_emulate_thread = furi_thread_alloc_ex("RfidEmulate", 2048, rfid_emulate_thread, NULL);
    furi_thread_set_priority(s_emulate_thread, FuriThreadPriorityHigh);
    furi_thread_start(s_emulate_thread);
}

void furi_hal_rfid_tim_emulate_dma_stop(void) {
    if(!s_emulating) return;

    s_emulating = false;
    if(s_emulate_thread) {
        furi_thread_join(s_emulate_thread);
        furi_thread_free(s_emulate_thread);
        s_emulate_thread = NULL;
    }
}

void furi_hal_rfid_set_read_period(uint32_t period) {
    (void)period;
}

void furi_hal_rfid_set_read_pulse(uint32_t pulse) {
    (void)pulse;
}

void furi_hal_rfid_comp_start(void) {
}

void furi_hal_rfid_comp_stop(void) {
}

void furi_hal_rfid_comp_set_callback(FuriHalRfidCompCallback callback, void* context) {
    (void)callback;
    (void)context;
}

void furi_hal_rfid_field_detect_start(void) {
}

void furi_hal_rfid_field_detect_stop(void) {
}

bool furi_hal_rfid_field_is_present(uint32_t* frequency) {
    (void)frequency;
    return false;
}

/* Write (T5577/EM4305 programming) only needs the same coil GPIO as
 * Emulate -- see furi_hal_rfid_tim_read_start()'s doc comment, which
 * reuses it to blind-program a tag via a gapped LEDC-generated field.
 * So this now tracks the same setting as furi_hal_rfid_is_emulate_supported()
 * rather than always being true; the two are kept as separate named
 * functions (not simply `!is_emulate_supported()`/one alias) since the
 * lfrfid scenes gate Emulate and Write independently, and that stays
 * correct if a future board ever supports one without the other (e.g. a
 * comparator-only addition that could enable a real analog Read/Write
 * path without touching Emulate). */
bool furi_hal_rfid_is_read_only(void) {
    rfid_load_settings();
    return rfid_coil_gpio == FURI_HAL_RFID_GPIO_UNSET;
}

#else /* !BOARD_HAS_RFID */

void furi_hal_rfid_init(void) {
    FURI_LOG_I(TAG, "RFID not available on this board");
}

void furi_hal_rfid_pins_reset(void) { }
void furi_hal_rfid_pin_pull_release(void) { }
void furi_hal_rfid_pin_pull_pulldown(void) { }
void furi_hal_rfid_tim_read_start(float freq, float duty_cycle) { (void)freq; (void)duty_cycle; }
void furi_hal_rfid_tim_read_pause(void) { }
void furi_hal_rfid_tim_read_continue(void) { }
void furi_hal_rfid_tim_read_stop(void) { }
void furi_hal_rfid_tim_read_capture_start(FuriHalRfidReadCaptureCallback cb, void* ctx) { (void)cb; (void)ctx; }
void furi_hal_rfid_tim_read_capture_stop(void) { }
void furi_hal_rfid_tim_emulate_dma_start(uint32_t* d, uint32_t* p, size_t l, FuriHalRfidDMACallback cb, void* ctx) { (void)d; (void)p; (void)l; (void)cb; (void)ctx; }
void furi_hal_rfid_tim_emulate_dma_stop(void) { }
void furi_hal_rfid_set_read_period(uint32_t p) { (void)p; }
void furi_hal_rfid_set_read_pulse(uint32_t p) { (void)p; }
void furi_hal_rfid_comp_start(void) { }
void furi_hal_rfid_comp_stop(void) { }
void furi_hal_rfid_comp_set_callback(FuriHalRfidCompCallback cb, void* ctx) { (void)cb; (void)ctx; }
void furi_hal_rfid_field_detect_start(void) { }
void furi_hal_rfid_field_detect_stop(void) { }
bool furi_hal_rfid_field_is_present(uint32_t* f) { (void)f; return false; }
bool furi_hal_rfid_is_read_only(void) { return true; }
const uint8_t* furi_hal_rfid_selectable_gpios(size_t* count) {
    if(count) *count = 0;
    return NULL;
}
uint8_t furi_hal_rfid_get_rx_gpio(void) { return 0; }
bool furi_hal_rfid_set_rx_gpio(uint8_t gpio) {
    (void)gpio;
    return false;
}
uint8_t furi_hal_rfid_get_coil_gpio(void) { return FURI_HAL_RFID_GPIO_UNSET; }
bool furi_hal_rfid_set_coil_gpio(uint8_t gpio) {
    (void)gpio;
    return false;
}
bool furi_hal_rfid_is_emulate_supported(void) { return false; }

#endif /* BOARD_HAS_RFID */
