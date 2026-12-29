#include "../lora_app_i.h"

static void tx_input_callback(void* context) {
    LoraApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, 0);
}

void lora_scene_tx_input_on_enter(void* context) {
    LoraApp* app = context;
    text_input_set_header_text(app->text_input, "Message to send");
    text_input_set_result_callback(
        app->text_input,
        tx_input_callback,
        app,
        app->message,
        sizeof(app->message),
        false);
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewTextInput);
}

bool lora_scene_tx_input_on_event(void* context, SceneManagerEvent event) {
    LoraApp* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    scene_manager_next_scene(app->scene_manager, LoraSceneTx);
    return true;
}

void lora_scene_tx_input_on_exit(void* context) {
    LoraApp* app = context;
    text_input_reset(app->text_input);
}
