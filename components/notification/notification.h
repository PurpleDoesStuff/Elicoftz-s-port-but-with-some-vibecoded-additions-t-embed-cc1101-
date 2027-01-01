#pragma once
#include "stdint.h"
#include "stdbool.h"
#include <furi_hal_resources.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RECORD_NOTIFICATION "notification"

typedef struct NotificationApp NotificationApp;
typedef struct {
    float frequency;
    float volume;
} NotificationMessageDataSound;

typedef struct {
    uint8_t value;
} NotificationMessageDataLed;

typedef struct {
    bool on;
} NotificationMessageDataVibro;

typedef struct {
    uint32_t length;
} NotificationMessageDataDelay;

typedef struct {
    float speaker_volume;
    bool vibro;
    float display_brightness;
} NotificationMessageDataForcedSettings;

typedef struct {
    uint16_t on_time;
    uint16_t period;
    Light color;
} NotificationMessageDataLedBlink;

typedef union {
    NotificationMessageDataSound sound;
    NotificationMessageDataLed led;
    NotificationMessageDataLedBlink led_blink;
    NotificationMessageDataVibro vibro;
    NotificationMessageDataDelay delay;
    NotificationMessageDataForcedSettings forced_settings;
} NotificationMessageData;

typedef enum {
    NotificationMessageTypeVibro,

    NotificationMessageTypeSoundOn,
    NotificationMessageTypeSoundOff,

    NotificationMessageTypeLedRed,
    NotificationMessageTypeLedGreen,
    NotificationMessageTypeLedBlue,

    NotificationMessageTypeLedBlinkStart,
    NotificationMessageTypeLedBlinkStop,
    NotificationMessageTypeLedBlinkColor,

    NotificationMessageTypeDelay,

    NotificationMessageTypeLedDisplayBacklight,
    NotificationMessageTypeLedDisplayBacklightForceOn,
    NotificationMessageTypeLedDisplayBacklightEnforceOn,
    NotificationMessageTypeLedDisplayBacklightEnforceAuto,

    NotificationMessageTypeDoNotReset,

    NotificationMessageTypeForceSpeakerVolumeSetting,
    NotificationMessageTypeForceVibroSetting,
    NotificationMessageTypeForceDisplayBrightnessSetting,

    NotificationMessageTypeLedBrightnessSettingApply,

    NotificationMessageTypeLcdContrastUpdate,
} NotificationMessageType;

typedef struct {
    NotificationMessageType type;
    NotificationMessageData data;
} NotificationMessage;

typedef const NotificationMessage* NotificationSequence[];

void notification_message(NotificationApp* app, const NotificationSequence* sequence);
void notification_message_block(NotificationApp* app, const NotificationSequence* sequence);

/** Immediately enter the normal dim idle stage and arm the configured sleep
 *  timer. Wake-mode locks are respected. */
void notification_display_dim(NotificationApp* app);

/** Re-read settings (backlight/dim timeout, colors, night shift, etc.) from
 * storage and re-apply them. notification_srv() already does this itself
 * once Storage/SD is confirmed up (it has to: its own first load, inside
 * notification_app_alloc(), runs before Storage's service thread has even
 * started, the same race furi_hal_rtc_init() has for locale settings -- see
 * that fix's comment in main/app_main.c). This is called a second time from
 * that same, independently-confirmed "Storage is definitely ready" point in
 * app_main.c as a belt-and-suspenders guarantee, since it's cheap and
 * idempotent if notification_srv's own retry already succeeded. No-op if
 * loading finds nothing newer than what's already applied. */
void notification_reload_settings(NotificationApp* app);

/**
 * @brief Send internal (apply to permanent layer) notification message. Think twice before use.
 *
 * @param app notification record content
 * @param sequence notification sequence
 */
void notification_internal_message(NotificationApp* app, const NotificationSequence* sequence);

/**
 * @brief Send internal (apply to permanent layer) notification message and wait for notification end. Think twice before use.
 *
 * @param app notification record content
 * @param sequence notification sequence
 */
void notification_internal_message_block(
    NotificationApp* app,
    const NotificationSequence* sequence);

#ifdef __cplusplus
}
#endif
