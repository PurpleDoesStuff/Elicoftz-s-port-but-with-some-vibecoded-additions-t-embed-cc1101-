/**
 * @file lora_radio.h
 * Small polled LoRa driver for SX1262 and SX1276/77/78/79 (RFM95..98).
 *
 * The driver has no platform dependencies: all pin and SPI access goes through
 * LoraHal. No DIO interrupt line is needed, IRQ flags are read over SPI.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LORA_MAX_PAYLOAD 255

typedef struct {
    void* ctx;
    /** One full-duplex transaction with NSS held low. rx may be NULL. */
    void (*transfer)(void* ctx, const uint8_t* tx, uint8_t* rx, size_t size);
    /** Drive the module reset line. NULL if RST is not wired. */
    void (*set_reset)(void* ctx, bool level);
    /** Read the SX126x BUSY line. NULL if not wired: fixed delays are used. */
    bool (*get_busy)(void* ctx);
    /** Drive external RXEN/TXEN switch lines. NULL if not wired. */
    void (*set_rf_switch)(void* ctx, bool rx, bool tx);
    void (*delay_ms)(void* ctx, uint32_t ms);
} LoraHal;

typedef enum {
    LoraChipAuto,
    LoraChipSx126x,
    LoraChipSx127x,
} LoraChip;

typedef enum {
    LoraBw62k5,
    LoraBw125k,
    LoraBw250k,
    LoraBw500k,
    LoraBwCount,
} LoraBandwidth;

typedef struct {
    uint32_t frequency_hz;
    LoraBandwidth bandwidth;
    uint8_t spreading_factor; /**< 7..12 */
    uint8_t coding_rate; /**< 5..8, meaning 4/5..4/8 */
    uint8_t sync_word; /**< SX127x style, e.g. 0x12 private, 0x34 public */
    uint16_t preamble;
    int8_t power_dbm;
    bool crc;
    uint8_t tcxo; /**< SX126x DIO3 TCXO: 0 off, 1=1.6V 2=1.7V 3=1.8V 4=2.2V 5=2.4V 6=2.7V 7=3.0V 8=3.3V */
    bool dio2_rf_switch; /**< SX126x: DIO2 drives the antenna switch */
} LoraConfig;

typedef struct {
    LoraHal hal;
    LoraChip chip; /**< Detected chip after lora_radio_init() */
    LoraConfig config;
    bool busy_timeout;
} LoraRadio;

typedef struct {
    uint8_t data[LORA_MAX_PAYLOAD];
    uint8_t size;
    int16_t rssi_dbm;
    int8_t snr_db;
} LoraPacket;

typedef enum {
    LoraRxNone,
    LoraRxPacket,
    LoraRxError, /**< CRC or header error, packet dropped */
} LoraRxResult;

/** Reset the module and detect it. chip = LoraChipAuto tries both families. */
bool lora_radio_init(LoraRadio* radio, const LoraHal* hal, LoraChip chip);

/** Apply modem settings. Leaves the radio in standby. */
bool lora_radio_configure(LoraRadio* radio, const LoraConfig* config);

/** Start sending. Poll lora_radio_tx_done() until it returns true. */
bool lora_radio_tx_start(LoraRadio* radio, const uint8_t* data, size_t size);
bool lora_radio_tx_done(LoraRadio* radio);

/** Start continuous receive. */
void lora_radio_rx_start(LoraRadio* radio);
LoraRxResult lora_radio_rx_poll(LoraRadio* radio, LoraPacket* packet);

/** Put the radio to sleep and turn the RF switch off. */
void lora_radio_sleep(LoraRadio* radio);

const char* lora_radio_chip_name(LoraChip chip);
uint32_t lora_radio_bandwidth_hz(LoraBandwidth bandwidth);

#ifdef __cplusplus
}
#endif
