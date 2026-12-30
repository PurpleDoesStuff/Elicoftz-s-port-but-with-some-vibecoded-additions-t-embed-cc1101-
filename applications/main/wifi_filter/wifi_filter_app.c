#include "wifi_filter_app.h"

#include <stdlib.h>
#include <string.h>

static bool wifi_filter_app_custom_event_callback(void* context, uint32_t event) {
    furi_assert(context);
    WifiFilterApp* app = context;
    return scene_manager_handle_custom_event(app->scene_manager, event);
}

static bool wifi_filter_app_back_event_callback(void* context) {
    furi_assert(context);
    WifiFilterApp* app = context;
    return scene_manager_handle_back_event(app->scene_manager);
}

static void wifi_filter_app_tick_event_callback(void* context) {
    furi_assert(context);
    WifiFilterApp* app = context;
    scene_manager_handle_tick_event(app->scene_manager);
}

static WifiFilterApp* wifi_filter_app_alloc(void) {
    WifiFilterApp* app = malloc(sizeof(WifiFilterApp));

    app->gui = furi_record_open(RECORD_GUI);

    // The service (wifi_filter_service SERVICE app) is already running by the
    // time the Main Menu can launch us -- this just opens the record it
    // registered at boot. Calling the alloc/register helper here too is
    // idempotent and only a safety net if boot order were ever changed.
    wifi_filter_srv_alloc_and_register();
    app->wf = furi_record_open(RECORD_WIFI_FILTER);
    wifi_filter_get_config(app->wf, &app->cfg);

    app->scene_manager = scene_manager_alloc(&wifi_filter_app_scene_handlers, app);
    app->view_dispatcher = view_dispatcher_alloc();

    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(
        app->view_dispatcher, wifi_filter_app_custom_event_callback);
    view_dispatcher_set_navigation_event_callback(
        app->view_dispatcher, wifi_filter_app_back_event_callback);
    view_dispatcher_set_tick_event_callback(
        app->view_dispatcher, wifi_filter_app_tick_event_callback, 500);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    view_dispatcher_add_view(app->view_dispatcher, WifiFilterAppViewSubmenu, submenu_get_view(app->submenu));

    app->widget = widget_alloc();
    view_dispatcher_add_view(app->view_dispatcher, WifiFilterAppViewWidget, widget_get_view(app->widget));

    app->text_input = text_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, WifiFilterAppViewTextInput, text_input_get_view(app->text_input));

    app->variable_item_list = variable_item_list_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, WifiFilterAppViewVariableItemList,
        variable_item_list_get_view(app->variable_item_list));

    app->text_buf = furi_string_alloc();
    memset(app->selected_client_mac, 0, sizeof(app->selected_client_mac));
    app->text_input_buf[0] = '\0';

    return app;
}

static void wifi_filter_app_free(WifiFilterApp* app) {
    view_dispatcher_remove_view(app->view_dispatcher, WifiFilterAppViewSubmenu);
    view_dispatcher_remove_view(app->view_dispatcher, WifiFilterAppViewWidget);
    view_dispatcher_remove_view(app->view_dispatcher, WifiFilterAppViewTextInput);
    view_dispatcher_remove_view(app->view_dispatcher, WifiFilterAppViewVariableItemList);

    submenu_free(app->submenu);
    widget_free(app->widget);
    text_input_free(app->text_input);
    variable_item_list_free(app->variable_item_list);

    scene_manager_free(app->scene_manager);
    view_dispatcher_free(app->view_dispatcher);

    furi_string_free(app->text_buf);

    // The background service (and the filter/bridge/watchdog/DNS proxy it
    // owns) keeps running after this app exits -- same "close the UI,
    // service stays up" model as the "wlan" app/Control Centre.
    furi_record_close(RECORD_WIFI_FILTER);
    furi_record_close(RECORD_GUI);

    free(app);
}

int32_t wifi_filter_app(void* p) {
    UNUSED(p);

    WifiFilterApp* app = wifi_filter_app_alloc();

    scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneMenu);
    view_dispatcher_run(app->view_dispatcher);

    wifi_filter_app_free(app);
    return 0;
}
