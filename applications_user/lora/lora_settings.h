#pragma once

#include <lora_radio.h>

/** GPIO number meaning "not wired". */
#define LORA_PIN_NONE 0xFF

typedef enum {
    LoraPinSck,
    LoraPinMosi,
    LoraPinMiso,
    LoraPinNss,
    LoraPinRst,
    LoraPinBusy,
    LoraPinRxen,
    LoraPinTxen,
    LoraPinCount,
} LoraPinRole;

typedef enum {
    LoraWiringQwiic, /**< 4 wires across the two Qwiic ports, software SPI */
    LoraWiringSharedSpi, /**< Board SPI lines (11/9/10), NSS on IO43 */
    LoraWiringCustom,
    LoraWiringCount,
} LoraWiring;

typedef struct {
    uint8_t pins[LoraPinCount];
    uint8_t chip; /**< LoraChip */
    LoraConfig radio;
} LoraSettings;

void lora_settings_load(LoraSettings* settings);
void lora_settings_save(const LoraSettings* settings);

void lora_settings_apply_wiring(LoraSettings* settings, LoraWiring wiring);
LoraWiring lora_settings_get_wiring(const LoraSettings* settings);

/** @return NULL if the pin map is usable, otherwise a short explanation. */
const char* lora_settings_check_pins(const LoraSettings* settings);
/** True if the board's own SPI bus is selected (hardware SPI). */
bool lora_settings_uses_shared_spi(const LoraSettings* settings);

const uint8_t* lora_settings_pin_choices(size_t* count);
const char* lora_settings_pin_label(uint8_t gpio);
const char* lora_settings_role_name(LoraPinRole role);
