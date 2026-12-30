#include "../wifi_filter_app.h"

#include <stdio.h>

enum ClientActionIndex {
    ClientActionKick,
    ClientActionBan,
    ClientActionWhitelist,
};

static void client_action_cb(void* context, uint32_t index) {
    WifiFilterApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

void wifi_filter_app_scene_client_action_on_enter(void* context) {
    WifiFilterApp* app = context;
    const uint8_t* mac = app->selected_client_mac;

    char header[24];
    snprintf(
        header, sizeof(header), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
        mac[4], mac[5]);
    submenu_set_header(app->submenu, header);

    submenu_add_item(app->submenu, "Kick", ClientActionKick, client_action_cb, app);
    submenu_add_item(app->submenu, "Ban", ClientActionBan, client_action_cb, app);
    submenu_add_item(app->submenu, "Whitelist", ClientActionWhitelist, client_action_cb, app);

    view_dispatcher_switch_to_view(app->view_dispatcher, WifiFilterAppViewSubmenu);
}

bool wifi_filter_app_scene_client_action_on_event(void* context, SceneManagerEvent event) {
    WifiFilterApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        const uint8_t* mac = app->selected_client_mac;
        switch(event.event) {
        case ClientActionKick:
            wifi_filter_kick_client(app->wf, mac);
            scene_manager_previous_scene(app->scene_manager);
            break;
        case ClientActionBan:
            wifi_filter_ban_mac(app->wf, mac);
            scene_manager_previous_scene(app->scene_manager);
            break;
        case ClientActionWhitelist:
            wifi_filter_whitelist_mac(app->wf, mac);
            scene_manager_previous_scene(app->scene_manager);
            break;
        default:
            break;
        }
        consumed = true;
    }

    return consumed;
}

void wifi_filter_app_scene_client_action_on_exit(void* context) {
    WifiFilterApp* app = context;
    submenu_reset(app->submenu);
}
