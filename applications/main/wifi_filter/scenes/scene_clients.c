#include "../wifi_filter_app.h"

#include <string.h>
#include <stdio.h>

#define CLIENTS_MAX WIFI_FILTER_MAX_CLIENTS_REPORTED

static WifiFilterClient s_clients[CLIENTS_MAX];
static uint16_t s_client_count = 0;

static void clients_submenu_cb(void* context, uint32_t index) {
    WifiFilterApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void clients_build(WifiFilterApp* app, bool force) {
    WifiFilterClient fresh[CLIENTS_MAX];
    uint16_t n = wifi_filter_list_clients(app->wf, fresh, CLIENTS_MAX);

    bool changed = force || n != s_client_count;
    if(!changed) {
        for(uint16_t i = 0; i < n; i++) {
            if(memcmp(fresh[i].mac, s_clients[i].mac, 6) != 0) {
                changed = true;
                break;
            }
        }
    }
    if(!changed) return;

    memcpy(s_clients, fresh, sizeof(WifiFilterClient) * n);
    s_client_count = n;

    submenu_reset(app->submenu);
    if(n == 0) {
        submenu_add_item(app->submenu, "No clients connected", 0, NULL, app);
    } else {
        char label[48];
        for(uint16_t i = 0; i < n; i++) {
            snprintf(
                label, sizeof(label), "%02X:%02X:%02X:%02X:%02X:%02X%s", fresh[i].mac[0],
                fresh[i].mac[1], fresh[i].mac[2], fresh[i].mac[3], fresh[i].mac[4],
                fresh[i].mac[5], fresh[i].whitelisted ? " *" : "");
            submenu_add_item(app->submenu, label, i, clients_submenu_cb, app);
        }
    }
}

void wifi_filter_app_scene_clients_on_enter(void* context) {
    WifiFilterApp* app = context;
    s_client_count = 0; // force a rebuild on fresh entry
    clients_build(app, true);
    view_dispatcher_switch_to_view(app->view_dispatcher, WifiFilterAppViewSubmenu);
}

bool wifi_filter_app_scene_clients_on_event(void* context, SceneManagerEvent event) {
    WifiFilterApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(s_client_count > 0 && event.event < s_client_count) {
            memcpy(app->selected_client_mac, s_clients[event.event].mac, 6);
            scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneClientAction);
        }
        consumed = true;
    } else if(event.type == SceneManagerEventTypeTick) {
        clients_build(app, false);
        consumed = true;
    }

    return consumed;
}

void wifi_filter_app_scene_clients_on_exit(void* context) {
    WifiFilterApp* app = context;
    submenu_reset(app->submenu);
}
