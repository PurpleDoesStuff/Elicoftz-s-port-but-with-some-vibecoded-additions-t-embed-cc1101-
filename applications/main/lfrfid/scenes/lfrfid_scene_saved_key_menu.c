#include "../lfrfid_i.h"
#include <dolphin/dolphin.h>

typedef enum {
    SubmenuIndexEmulate,
    SubmenuIndexWrite,
    SubmenuIndexWriteAndSetPass,
    SubmenuIndexEdit,
    SubmenuIndexRename,
    SubmenuIndexDelete,
    SubmenuIndexInfo,
} SubmenuIndex;

static void lfrfid_scene_saved_key_menu_submenu_callback(void* context, uint32_t index) {
    LfRfid* app = context;

    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

void lfrfid_scene_saved_key_menu_on_enter(void* context) {
    LfRfid* app = context;
    Submenu* submenu = app->submenu;

    // Emulate and Write/Write-and-set-password are gated separately: Emulate
    // only needs a coil GPIO configured (see furi_hal_rfid_is_emulate_supported()),
    // while Write still needs comparator/field-detect hardware support that
    // isn't implemented, so it stays hidden via furi_hal_rfid_is_read_only()
    // even once a coil is wired up for Emulate.
    if(furi_hal_rfid_is_emulate_supported()) {
        submenu_add_item(
            submenu,
            "Emulate",
            SubmenuIndexEmulate,
            lfrfid_scene_saved_key_menu_submenu_callback,
            app);
    }
    if(!furi_hal_rfid_is_read_only()) {
        submenu_add_item(
            submenu, "Write", SubmenuIndexWrite, lfrfid_scene_saved_key_menu_submenu_callback, app);
        submenu_add_item(
            submenu,
            "Write and set password",
            SubmenuIndexWriteAndSetPass,
            lfrfid_scene_saved_key_menu_submenu_callback,
            app);
    }
    submenu_add_item(
        submenu, "Edit", SubmenuIndexEdit, lfrfid_scene_saved_key_menu_submenu_callback, app);
    submenu_add_item(
        submenu, "Rename", SubmenuIndexRename, lfrfid_scene_saved_key_menu_submenu_callback, app);
    submenu_add_item(
        submenu, "Delete", SubmenuIndexDelete, lfrfid_scene_saved_key_menu_submenu_callback, app);
    submenu_add_item(
        submenu, "Info", SubmenuIndexInfo, lfrfid_scene_saved_key_menu_submenu_callback, app);

    // Item IDs are fixed enum values regardless of which are actually added
    // above (submenu_add_item takes an explicit ID, not an insertion index),
    // so restoring the same ID is safe even when the previously-selected
    // item isn't present this time -- it just won't match anything and the
    // submenu keeps its own default (first visible item).
    uint32_t selected_item =
        scene_manager_get_scene_state(app->scene_manager, LfRfidSceneSavedKeyMenu);
    submenu_set_selected_item(submenu, selected_item);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewSubmenu);
}

bool lfrfid_scene_saved_key_menu_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubmenuIndexEmulate && furi_hal_rfid_is_emulate_supported()) {
            scene_manager_next_scene(app->scene_manager, LfRfidSceneEmulate);
            dolphin_deed(DolphinDeedRfidEmulate);
            consumed = true;
        } else if(event.event == SubmenuIndexWrite && !furi_hal_rfid_is_read_only()) {
            scene_manager_next_scene(app->scene_manager, LfRfidSceneWrite);
            consumed = true;
        } else if(event.event == SubmenuIndexWriteAndSetPass && !furi_hal_rfid_is_read_only()) {
            scene_manager_set_scene_state(
                app->scene_manager, LfRfidSceneEnterPassword, LfRfidSceneWriteAndSetPass);
            scene_manager_next_scene(app->scene_manager, LfRfidSceneEnterPassword);
            consumed = true;
        } else if(event.event == SubmenuIndexEdit) {
            scene_manager_next_scene(app->scene_manager, LfRfidSceneSaveData);
            consumed = true;
        } else if(event.event == SubmenuIndexRename) {
            scene_manager_next_scene(app->scene_manager, LfRfidSceneSaveName);
            consumed = true;
        } else if(event.event == SubmenuIndexDelete) {
            scene_manager_next_scene(app->scene_manager, LfRfidSceneDeleteConfirm);
            consumed = true;
        } else if(event.event == SubmenuIndexInfo) {
            scene_manager_next_scene(app->scene_manager, LfRfidSceneSavedInfo);
            consumed = true;
        }
        scene_manager_set_scene_state(app->scene_manager, LfRfidSceneSavedKeyMenu, event.event);

    } else if(event.type == SceneManagerEventTypeBack) {
        scene_manager_set_scene_state(app->scene_manager, LfRfidSceneSavedKeyMenu, 0);
    }

    return consumed;
}

void lfrfid_scene_saved_key_menu_on_exit(void* context) {
    LfRfid* app = context;

    submenu_reset(app->submenu);
}
