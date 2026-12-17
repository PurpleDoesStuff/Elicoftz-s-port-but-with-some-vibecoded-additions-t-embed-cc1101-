#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <furi.h>
#include <furi_hal.h>
#include "bad_usb_hid.h"

typedef enum {
    BadUsbStateInit,
    BadUsbStateNotConnected,
    BadUsbStateIdle,
    BadUsbStateWillRun,
    BadUsbStateRunning,
    BadUsbStateDelay,
    BadUsbStateStringDelay,
    BadUsbStateWaitForBtn,
    BadUsbStatePaused,
    BadUsbStateDone,
    BadUsbStateScriptError,
    BadUsbStateFileError,
} BadUsbWorkerState;

typedef struct {
    BadUsbWorkerState state;
    size_t line_cur;
    size_t line_nb;
    uint32_t delay_remain;
    size_t error_line;
    char error[64];
    uint32_t elapsed;
} BadUsbState;

typedef struct BadUsbScript BadUsbScript;

BadUsbScript* bad_usb_script_open(
    FuriString* file_path,
    BadUsbHidInterface* interface,
    BadUsbHidConfig* hid_cfg,
    bool load_id_cfg);

void bad_usb_script_close(BadUsbScript* bad_usb);

/**
 * Begin closing a script without blocking the calling thread.
 *
 * Signals the worker to stop, then hands off joining and freeing it to a
 * short-lived helper thread. Use this instead of bad_usb_script_close() from
 * the GUI/view-dispatcher thread: if the worker's teardown stalls (closing
 * the script file, deiniting the active HID/BLE backend), the stall is
 * confined to the helper thread instead of freezing the whole UI.
 *
 * The caller must eventually pass the returned FuriThread* to
 * bad_usb_script_reap_async() (just not synchronously/immediately) so it
 * doesn't leak. Never call furi_thread_join()/furi_thread_free() on it
 * directly from the same thread that is about to need the GUI again.
 */
FuriThread* bad_usb_script_close_async(BadUsbScript* bad_usb);

/**
 * Join and free a FuriThread* previously returned by
 * bad_usb_script_close_async(), if it has already finished or you are in a
 * context where blocking briefly is acceptable (e.g. app teardown). Safe to
 * call with NULL.
 */
void bad_usb_script_reap_async(FuriThread* closing_thread);

void bad_usb_script_set_keyboard_layout(BadUsbScript* bad_usb, FuriString* layout_path);

void bad_usb_script_start(BadUsbScript* bad_usb);

void bad_usb_script_stop(BadUsbScript* bad_usb);

void bad_usb_script_start_stop(BadUsbScript* bad_usb);

void bad_usb_script_pause_resume(BadUsbScript* bad_usb);

BadUsbState* bad_usb_script_get_state(BadUsbScript* bad_usb);

#ifdef __cplusplus
}
#endif
