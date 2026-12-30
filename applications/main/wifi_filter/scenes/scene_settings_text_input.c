#include "../wifi_filter_app.h"

#include <string.h>

enum TextInputField {
    TextInputFieldUpstreamSsid = 0,
    TextInputFieldHotspotSsid = 1,
    TextInputFieldHotspotPassword = 2,
};

static void settings_text_input_done_cb(void* context) {
    WifiFilterApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, 1);
}

// Points target/target_size at the cfg field matching the scene-state field
// index set by scene_settings.c just before navigating here.
static void resolve_field(WifiFilterApp* app, uint32_t field, char** target, size_t* target_size, const char** header) {
    switch(field) {
    case TextInputFieldHotspotSsid:
        *header = "Hotspot SSID:";
        *target = app->cfg.hotspot_ssid;
        *target_size = sizeof(app->cfg.hotspot_ssid);
        break;
    case TextInputFieldHotspotPassword:
        *header = "Hotspot Password:";
        *target = app->cfg.hotspot_password;
        *target_size = sizeof(app->cfg.hotspot_password);
        break;
    case TextInputFieldUpstreamSsid:
    default:
        *header = "Upstream SSID:";
        *target = app->cfg.upstream_ssid;
        *target_size = sizeof(app->cfg.upstream_ssid);
        break;
    }
}

void wifi_filter_app_scene_settings_text_input_on_enter(void* context) {
    WifiFilterApp* app = context;
    uint32_t field =
        scene_manager_get_scene_state(app->scene_manager, WifiFilterAppSceneSettingsTextInput);

    char* target;
    size_t target_size;
    const char* header;
    resolve_field(app, field, &target, &target_size, &header);

    size_t copy_size =
        target_size < sizeof(app->text_input_buf) ? target_size : sizeof(app->text_input_buf);
    strncpy(app->text_input_buf, target, copy_size - 1);
    app->text_input_buf[copy_size - 1] = '\0';

    text_input_set_header_text(app->text_input, header);
    text_input_set_result_callback(
        app->text_input, settings_text_input_done_cb, app, app->text_input_buf, copy_size, false);

    view_dispatcher_switch_to_view(app->view_dispatcher, WifiFilterAppViewTextInput);
}

bool wifi_filter_app_scene_settings_text_input_on_event(void* context, SceneManagerEvent event) {
    WifiFilterApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        uint32_t field = scene_manager_get_scene_state(
            app->scene_manager, WifiFilterAppSceneSettingsTextInput);

        char* target;
        size_t target_size;
        const char* header;
        resolve_field(app, field, &target, &target_size, &header);

        strncpy(target, app->text_input_buf, target_size - 1);
        target[target_size - 1] = '\0';
        wifi_filter_set_config(app->wf, &app->cfg);

        scene_manager_previous_scene(app->scene_manager);
        consumed = true;
    }

    return consumed;
}

void wifi_filter_app_scene_settings_text_input_on_exit(void* context) {
    WifiFilterApp* app = context;
    text_input_reset(app->text_input);
}
