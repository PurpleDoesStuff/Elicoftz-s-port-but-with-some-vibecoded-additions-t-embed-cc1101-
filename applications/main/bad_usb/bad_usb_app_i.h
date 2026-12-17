#pragma once

#include "bad_usb_app.h"
#include "scenes/bad_usb_scene.h"
#include "helpers/ducky_script.h"
#include "helpers/bad_usb_hid.h"

#include <gui/gui.h>
#include <assets_icons.h>
#include <gui/view_dispatcher.h>
#include <gui/scene_manager.h>
#include <dialogs/dialogs.h>
#include <gui/modules/variable_item_list.h>
#include <gui/modules/text_input.h>
#include <gui/modules/byte_input.h>
#include <gui/modules/widget.h>
#include <gui/modules/popup.h>
#include "views/bad_usb_view.h"
#include <furi_hal_usb.h>
#include <storage/storage.h>

#define BAD_USB_APP_BASE_FOLDER        EXT_PATH("badusb")
#define BAD_USB_APP_PATH_LAYOUT_FOLDER BAD_USB_APP_BASE_FOLDER "/assets/layouts"
#define BAD_USB_APP_SCRIPT_EXTENSION   ".txt"
#define BAD_USB_APP_LAYOUT_EXTENSION   ".kl"

typedef enum {
    BadUsbAppErrorNoFiles,
    BadUsbAppErrorCloseRpc,
} BadUsbAppError;

struct BadUsbApp {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    DialogsApp* dialogs;
    Widget* widget;
    Popup* popup;
    VariableItemList* var_item_list;
    TextInput* text_input;
    ByteInput* byte_input;

    char ble_name_buf[FURI_HAL_BT_ADV_NAME_LENGTH];
    uint8_t ble_mac_buf[GAP_MAC_ADDR_SIZE];
    char usb_name_buf[HID_MANUF_PRODUCT_NAME_LEN];
    uint16_t usb_vidpid_buf[2];

    BadUsbAppError error;
    FuriString* file_path;
    FuriString* keyboard_layout;
    BadUsb* bad_usb_view;
    BadUsbScript* bad_usb_script;
    // In-flight helper thread from bad_usb_app_close_script_async(), if any.
    // See that function's comment for why this exists.
    FuriThread* closing_thread;

    BadUsbHidInterface interface;
    BadUsbHidConfig user_hid_cfg;
    BadUsbHidConfig script_hid_cfg;
    FuriHalUsbInterface* usb_if_prev;
    uint32_t recent_script_item_index;
};

typedef enum {
    BadUsbAppViewWidget,
    BadUsbAppViewPopup,
    BadUsbAppViewWork,
    BadUsbAppViewConfig,
    BadUsbAppViewByteInput,
    BadUsbAppViewTextInput,
} BadUsbAppView;

void bad_usb_set_interface(BadUsbApp* app, BadUsbHidInterface interface);

/**
 * Close app->bad_usb_script (if any) without blocking the caller.
 *
 * Every scene used to call bad_usb_script_close() directly, which joins the
 * worker thread synchronously. If the worker's teardown ever stalls (closing
 * the script file, deiniting the active HID/BLE backend) — which has been
 * observed on both the USB and BLE backends on this port — that blocks the
 * GUI/view-dispatcher thread forever, freezing the whole UI. This routes
 * through bad_usb_script_close_async() instead, so a stall is confined to a
 * short-lived helper thread. At most one such helper is kept in flight: a
 * new call reaps the previous one first (by then it has almost always
 * already finished, so this is normally instant).
 *
 * Sets app->bad_usb_script to NULL. Safe to call when it is already NULL.
 */
void bad_usb_app_close_script_async(BadUsbApp* app);
