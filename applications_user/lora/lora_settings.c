#include "lora_settings.h"

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/saved_struct.h>
#include <string.h>

#include BOARD_INCLUDE

#define LORA_DATA_DIR         EXT_PATH("apps_data/lora")
#define LORA_SETTINGS_PATH    EXT_PATH("apps_data/lora/lora.settings")
#define LORA_SETTINGS_MAGIC   (0x4C)
#define LORA_SETTINGS_VERSION (1)

/* Only pins that reach a connector or belong to the shared SPI bus. */
static const uint8_t pin_choices[] = {
    LORA_PIN_NONE,
    BOARD_PIN_QWIIC_SCL,
    BOARD_PIN_QWIIC_SDA,
    BOARD_PIN_RFID_TX,
    BOARD_PIN_RFID_RX,
    BOARD_PIN_CC1101_SCK,
    BOARD_PIN_CC1101_MOSI,
    BOARD_PIN_CC1101_MISO,
};

static const char* const pin_labels[] = {
    "None",
    "18 SCL",
    "8 SDA",
    "43 TX",
    "44 RX",
    "11 SCK",
    "9 MOSI",
    "10 MISO",
};

_Static_assert(COUNT_OF(pin_choices) == COUNT_OF(pin_labels), "pin table mismatch");

/* Software SPI over both Qwiic ports. SCK on SCL and MOSI on SDA matters:
 * MOSI only changes while SCK is low, so the I2C chips sharing those lines
 * never see a START condition and ignore the traffic. */
static const uint8_t wiring_qwiic[LoraPinCount] = {
    [LoraPinSck] = BOARD_PIN_QWIIC_SCL,
    [LoraPinMosi] = BOARD_PIN_QWIIC_SDA,
    [LoraPinMiso] = BOARD_PIN_RFID_RX,
    [LoraPinNss] = BOARD_PIN_RFID_TX,
    [LoraPinRst] = LORA_PIN_NONE,
    [LoraPinBusy] = LORA_PIN_NONE,
    [LoraPinRxen] = LORA_PIN_NONE,
    [LoraPinTxen] = LORA_PIN_NONE,
};

static const uint8_t wiring_shared[LoraPinCount] = {
    [LoraPinSck] = BOARD_PIN_CC1101_SCK,
    [LoraPinMosi] = BOARD_PIN_CC1101_MOSI,
    [LoraPinMiso] = BOARD_PIN_CC1101_MISO,
    [LoraPinNss] = BOARD_PIN_RFID_TX,
    [LoraPinRst] = LORA_PIN_NONE,
    [LoraPinBusy] = LORA_PIN_NONE,
    [LoraPinRxen] = LORA_PIN_NONE,
    [LoraPinTxen] = LORA_PIN_NONE,
};

static void lora_settings_defaults(LoraSettings* settings) {
    memset(settings, 0, sizeof(*settings));
    lora_settings_apply_wiring(settings, LoraWiringQwiic);
    settings->chip = LoraChipAuto;
    settings->radio = (LoraConfig){
        .frequency_hz = 915000000,
        .bandwidth = LoraBw125k,
        .spreading_factor = 7,
        .coding_rate = 5,
        .sync_word = 0x12,
        .preamble = 8,
        .power_dbm = 14,
        .crc = true,
        .tcxo = 0,
        .dio2_rf_switch = true,
    };
}

void lora_settings_load(LoraSettings* settings) {
    if(!saved_struct_load(
           LORA_SETTINGS_PATH,
           settings,
           sizeof(*settings),
           LORA_SETTINGS_MAGIC,
           LORA_SETTINGS_VERSION) ||
       settings->chip > LoraChipSx127x || settings->radio.bandwidth >= LoraBwCount) {
        lora_settings_defaults(settings);
    }
}

void lora_settings_save(const LoraSettings* settings) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, EXT_PATH("apps_data"));
    storage_simply_mkdir(storage, LORA_DATA_DIR);
    furi_record_close(RECORD_STORAGE);

    if(!saved_struct_save(
           LORA_SETTINGS_PATH,
           settings,
           sizeof(*settings),
           LORA_SETTINGS_MAGIC,
           LORA_SETTINGS_VERSION)) {
        FURI_LOG_E("LoRa", "Failed to save settings");
    }
}

void lora_settings_apply_wiring(LoraSettings* settings, LoraWiring wiring) {
    if(wiring == LoraWiringQwiic) {
        memcpy(settings->pins, wiring_qwiic, sizeof(settings->pins));
    } else if(wiring == LoraWiringSharedSpi) {
        memcpy(settings->pins, wiring_shared, sizeof(settings->pins));
    }
}

LoraWiring lora_settings_get_wiring(const LoraSettings* settings) {
    if(!memcmp(settings->pins, wiring_qwiic, sizeof(settings->pins))) return LoraWiringQwiic;
    if(!memcmp(settings->pins, wiring_shared, sizeof(settings->pins))) {
        return LoraWiringSharedSpi;
    }
    return LoraWiringCustom;
}

bool lora_settings_uses_shared_spi(const LoraSettings* settings) {
    return settings->pins[LoraPinSck] == BOARD_PIN_CC1101_SCK &&
           settings->pins[LoraPinMosi] == BOARD_PIN_CC1101_MOSI &&
           settings->pins[LoraPinMiso] == BOARD_PIN_CC1101_MISO;
}

static bool is_shared_bus_pin(uint8_t gpio) {
    return gpio == BOARD_PIN_CC1101_SCK || gpio == BOARD_PIN_CC1101_MOSI ||
           gpio == BOARD_PIN_CC1101_MISO;
}

const char* lora_settings_check_pins(const LoraSettings* settings) {
    const uint8_t* pins = settings->pins;
    const bool shared = lora_settings_uses_shared_spi(settings);

    for(size_t i = 0; i < LoraPinCount; i++) {
        if(pins[i] == LORA_PIN_NONE) {
            if(i <= LoraPinNss) return "SCK, MOSI, MISO and\nNSS must be set";
            continue;
        }
        for(size_t j = i + 1; j < LoraPinCount; j++) {
            if(pins[i] == pins[j]) return "Two signals share\nthe same pin";
        }
        const bool spi_data = i <= LoraPinMiso;
        if(is_shared_bus_pin(pins[i]) && !(shared && spi_data)) {
            return "IO9/10/11 only work\nas SCK11 MOSI9 MISO10";
        }
    }
    return NULL;
}

const uint8_t* lora_settings_pin_choices(size_t* count) {
    *count = COUNT_OF(pin_choices);
    return pin_choices;
}

const char* lora_settings_pin_label(uint8_t gpio) {
    for(size_t i = 0; i < COUNT_OF(pin_choices); i++) {
        if(pin_choices[i] == gpio) return pin_labels[i];
    }
    return "?";
}

const char* lora_settings_role_name(LoraPinRole role) {
    static const char* const names[LoraPinCount] = {
        "SCK", "MOSI", "MISO", "NSS/CS", "RST", "BUSY", "RXEN", "TXEN"};
    return role < LoraPinCount ? names[role] : "?";
}
