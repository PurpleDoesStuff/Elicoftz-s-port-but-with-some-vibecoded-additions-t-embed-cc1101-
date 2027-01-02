/**
 * @file furi_hal_rfid.h
 * RFID HAL API
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Initialize RFID subsystem
 */
void furi_hal_rfid_init(void);

/** Config rfid pins to reset state
 */
void furi_hal_rfid_pins_reset(void);

/** Release rfid pull pin
 */
void furi_hal_rfid_pin_pull_release(void);

/** Pulldown rfid pull pin
 */
void furi_hal_rfid_pin_pull_pulldown(void);

/** Start read timer
 * @param      freq        timer frequency
 * @param      duty_cycle  timer duty cycle, 0.0-1.0
 */
void furi_hal_rfid_tim_read_start(float freq, float duty_cycle);

/** Pause read timer, to be able to continue later
 */
void furi_hal_rfid_tim_read_pause(void);

/** Continue read timer
 */
void furi_hal_rfid_tim_read_continue(void);

/** Stop read timer
 */
void furi_hal_rfid_tim_read_stop(void);

typedef void (*FuriHalRfidReadCaptureCallback)(bool level, uint32_t duration, void* context);

void furi_hal_rfid_tim_read_capture_start(FuriHalRfidReadCaptureCallback callback, void* context);

void furi_hal_rfid_tim_read_capture_stop(void);

typedef void (*FuriHalRfidDMACallback)(bool half, void* context);

void furi_hal_rfid_tim_emulate_dma_start(
    uint32_t* duration,
    uint32_t* pulse,
    size_t length,
    FuriHalRfidDMACallback callback,
    void* context);

void furi_hal_rfid_tim_emulate_dma_stop(void);

/** Set read timer period
 *
 * @param      period  overall duration
 */
void furi_hal_rfid_set_read_period(uint32_t period);

/** Set read timer pulse
 *
 * @param      pulse  duration of high level
 */
void furi_hal_rfid_set_read_pulse(uint32_t pulse);

/** Start/Enable comparator */
void furi_hal_rfid_comp_start(void);

/** Stop/Disable comparator */
void furi_hal_rfid_comp_stop(void);

typedef void (*FuriHalRfidCompCallback)(bool level, void* context);

/** Set comparator callback */
void furi_hal_rfid_comp_set_callback(FuriHalRfidCompCallback callback, void* context);

/** Start/Enable Field Presence detect */
void furi_hal_rfid_field_detect_start(void);

/** Stop/Disable Field Presence detect */
void furi_hal_rfid_field_detect_stop(void);

/** Check Field Presence
 *
 * @param[out] frequency  pointer to frequency value to be set if filed detected
 *
 * @return     true if field is present, false if not
 */
bool furi_hal_rfid_field_is_present(uint32_t* frequency);
bool furi_hal_rfid_is_read_only(void);

/** GPIOs that can be used as the RDM6300 UART receive input. */
const uint8_t* furi_hal_rfid_selectable_gpios(size_t* count);

/** Get or change the GPIO receiving the RDM6300's UART output. */
uint8_t furi_hal_rfid_get_rx_gpio(void);
bool furi_hal_rfid_set_rx_gpio(uint8_t gpio);

/** Sentinel for furi_hal_rfid_get_coil_gpio()/furi_hal_rfid_set_coil_gpio():
 * no coil GPIO is configured. */
#define FURI_HAL_RFID_GPIO_UNSET 0xFFu

/** Get or change the GPIO driving an external 125 kHz coil (through a
 * driver transistor -- this pin is not strong enough on its own to drive a
 * coil directly). Used for both Emulate (furi_hal_rfid_tim_emulate_dma_start())
 * and Write (furi_hal_rfid_tim_read_start() and friends, used by
 * t5577.c/em4305.c to blind-program a tag). FURI_HAL_RFID_GPIO_UNSET means
 * no coil is configured, which is the default: both stay unsupported until
 * a pin is set here. */
uint8_t furi_hal_rfid_get_coil_gpio(void);
bool furi_hal_rfid_set_coil_gpio(uint8_t gpio);

/** True once a coil GPIO is configured via furi_hal_rfid_set_coil_gpio() --
 * i.e. furi_hal_rfid_tim_emulate_dma_start() will actually drive a signal
 * instead of silently doing nothing. Kept as a separate named function from
 * furi_hal_rfid_is_read_only() (which gates Write/Write+password) rather
 * than a bare alias, since the lfrfid UI gates Emulate and Write
 * independently and a future board could support one without the other
 * (e.g. a comparator addition enabling Write without touching Emulate, or
 * vice versa) -- today they track the same coil_gpio setting and so are
 * always equal. */
bool furi_hal_rfid_is_emulate_supported(void);

#ifdef __cplusplus
}
#endif
