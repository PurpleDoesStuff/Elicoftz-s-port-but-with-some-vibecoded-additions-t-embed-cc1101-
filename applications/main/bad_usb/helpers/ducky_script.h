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
 * bad_usb_script_close_async(), waiting up to timeout_ms for it to finish.
 * Safe to call with NULL (returns true immediately).
 *
 * The worker's teardown this waits on can itself call into the BT service
 * (hid_ble_deinit -> bt_disconnect()/bt_profile_restore_default()), which
 * waits with no timeout of its own for the BT service's worker thread to
 * answer. If that thread is ever wedged, the close can hang forever -- so
 * this function bounds the wait instead of joining unconditionally.
 *
 * Returns true if the thread had already finished and was joined and freed.
 * Returns false if it was still running after timeout_ms: in that case
 * nothing is joined or freed, and the FuriThread* is abandoned (its TCB and
 * the worker's own stack leak) rather than risk blocking the caller
 * forever. That tradeoff only matters in this rare, already-abnormal case;
 * letting it block here would freeze whatever called this, often the main
 * GUI/view-dispatcher thread during app exit (the original bug this is
 * fixing: pressing Back after a script finished or was stopped and the
 * whole app seeming to freeze instead of returning to the menu).
 */
bool bad_usb_script_reap_async(FuriThread* closing_thread, uint32_t timeout_ms);

void bad_usb_script_set_keyboard_layout(BadUsbScript* bad_usb, FuriString* layout_path);

void bad_usb_script_start(BadUsbScript* bad_usb);

void bad_usb_script_stop(BadUsbScript* bad_usb);

void bad_usb_script_start_stop(BadUsbScript* bad_usb);

void bad_usb_script_pause_resume(BadUsbScript* bad_usb);

BadUsbState* bad_usb_script_get_state(BadUsbScript* bad_usb);

#ifdef __cplusplus
}
#endif
