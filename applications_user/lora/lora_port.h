/**
 * Board glue for the LoRa driver: hardware SPI on the shared bus or software
 * SPI on any other pins.
 */
#pragma once

#include "lora_settings.h"

typedef struct LoraPort LoraPort;

/** Claim the pins, reset and detect the module, apply the radio settings.
 * @return NULL on failure, with *error pointing at a message. */
LoraPort* lora_port_open(const LoraSettings* settings, const char** error);

/** Sleep the radio and give every pin back. */
void lora_port_close(LoraPort* port);

LoraRadio* lora_port_radio(LoraPort* port);
