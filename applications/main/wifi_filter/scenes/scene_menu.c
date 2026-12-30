#include "../wifi_filter_app.h"

enum SubmenuIndex {
    SubmenuIndexToggle,
    SubmenuIndexStatus,
    SubmenuIndexClients,
    SubmenuIndexDnsLog,
    SubmenuIndexSettings,
};

static void wifi_filter_scene_menu_submenu_callback(void* context, uint32_t index) {
    WifiFilterApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void menu_build(WifiFilterApp* app) {
    submenu_reset(app->submenu);
    bool running = wifi_filter_is_running(app->wf);
    submenu_add_item(
        app->submenu, running ? "Stop Filter" : "Start Filter", SubmenuIndexToggle,
        wifi_filter_scene_menu_submenu_callback, app);
    submenu_add_item(
        app->submenu, "Status", SubmenuIndexStatus, wifi_filter_scene_menu_submenu_callback, app);
    submenu_add_item(
        app->submenu, "Clients", SubmenuIndexClients, wifi_filter_scene_menu_submenu_callback, app);
    submenu_add_item(
        app->submenu, "DNS Activity", SubmenuIndexDnsLog, wifi_filter_scene_menu_submenu_callback,
        app);
    submenu_add_item(
        app->submenu, "Settings", SubmenuIndexSettings, wifi_filter_scene_menu_submenu_callback,
        app);
}

void wifi_filter_app_scene_menu_on_enter(void* context) {
    WifiFilterApp* app = context;
    menu_build(app);
    submenu_set_selected_item(
        app->submenu, scene_manager_get_scene_state(app->scene_manager, WifiFilterAppSceneMenu));
    view_dispatcher_switch_to_view(app->view_dispatcher, WifiFilterAppViewSubmenu);
}

bool wifi_filter_app_scene_menu_on_event(void* context, SceneManagerEvent event) {
    WifiFilterApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        scene_manager_set_scene_state(app->scene_manager, WifiFilterAppSceneMenu, event.event);
        switch(event.event) {
        case SubmenuIndexToggle: {
            if(wifi_filter_is_running(app->wf)) {
                wifi_filter_stop(app->wf);
                menu_build(app);
            } else {
                wifi_filter_get_config(app->wf, &app->cfg);
                if(!app->cfg.upstream_ssid[0] || !app->cfg.hotspot_ssid[0]) {
                    // Nothing to connect to / nothing to broadcast yet --
                    // send the user to Settings instead of silently failing.
                    scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneSettings);
                } else {
                    wifi_filter_start(app->wf);
                    menu_build(app);
                }
            }
            consumed = true;
            break;
        }
        case SubmenuIndexStatus:
            scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneStatus);
            consumed = true;
            break;
        case SubmenuIndexClients:
            scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneClients);
            consumed = true;
            break;
        case SubmenuIndexDnsLog:
            scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneDnsLog);
            consumed = true;
            break;
        case SubmenuIndexSettings:
            wifi_filter_get_config(app->wf, &app->cfg);
            scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneSettings);
            consumed = true;
            break;
        default:
            break;
        }
    }

    return consumed;
}

void wifi_filter_app_scene_menu_on_exit(void* context) {
    WifiFilterApp* app = context;
    submenu_reset(app->submenu);
}
