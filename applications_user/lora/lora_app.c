#include "lora_app_i.h"

#include <stdlib.h>
#include <string.h>

static bool lora_app_custom_event(void* context, uint32_t event) {
    LoraApp* app = context;
    return scene_manager_handle_custom_event(app->scene_manager, event);
}

static bool lora_app_back_event(void* context) {
    LoraApp* app = context;
    return scene_manager_handle_back_event(app->scene_manager);
}

static void lora_app_tick_event(void* context) {
    LoraApp* app = context;
    scene_manager_handle_tick_event(app->scene_manager);
}

void lora_app_show_message(LoraApp* app, const char* title, const char* text) {
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 4, AlignCenter, AlignTop, FontPrimary, title);
    widget_add_string_multiline_element(
        app->widget, 64, 36, AlignCenter, AlignCenter, FontSecondary, text);
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewWidget);
}

static LoraApp* lora_app_alloc(void) {
    LoraApp* app = malloc(sizeof(LoraApp));
    memset(app, 0, sizeof(LoraApp));
    lora_settings_load(&app->settings);
    app->log = furi_string_alloc();
    strlcpy(app->message, "Hello LoRa", sizeof(app->message));

    app->gui = furi_record_open(RECORD_GUI);
    app->scene_manager = scene_manager_alloc(&lora_scene_handlers, app);
    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(app->view_dispatcher, lora_app_custom_event);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, lora_app_back_event);
    view_dispatcher_set_tick_event_callback(app->view_dispatcher, lora_app_tick_event, 50);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, LoraViewSubmenu, submenu_get_view(app->submenu));
    app->var_list = variable_item_list_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, LoraViewVarList, variable_item_list_get_view(app->var_list));
    app->text_input = text_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, LoraViewTextInput, text_input_get_view(app->text_input));
    app->number_input = number_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, LoraViewNumberInput, number_input_get_view(app->number_input));
    app->text_box = text_box_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, LoraViewTextBox, text_box_get_view(app->text_box));
    app->widget = widget_alloc();
    view_dispatcher_add_view(app->view_dispatcher, LoraViewWidget, widget_get_view(app->widget));
    return app;
}

static void lora_app_free(LoraApp* app) {
    lora_port_close(app->port);

    for(uint32_t view = LoraViewSubmenu; view <= LoraViewWidget; view++) {
        view_dispatcher_remove_view(app->view_dispatcher, view);
    }
    submenu_free(app->submenu);
    variable_item_list_free(app->var_list);
    text_input_free(app->text_input);
    number_input_free(app->number_input);
    text_box_free(app->text_box);
    widget_free(app->widget);

    view_dispatcher_free(app->view_dispatcher);
    scene_manager_free(app->scene_manager);
    furi_record_close(RECORD_GUI);
    furi_string_free(app->log);
    free(app);
}

int32_t lora_app(void* p) {
    UNUSED(p);
    LoraApp* app = lora_app_alloc();
    scene_manager_next_scene(app->scene_manager, LoraSceneStart);
    view_dispatcher_run(app->view_dispatcher);
    lora_app_free(app);
    return 0;
}
