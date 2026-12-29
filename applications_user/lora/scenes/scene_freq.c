#include "../lora_app_i.h"

static void freq_callback(void* context, int32_t khz) {
    LoraApp* app = context;
    app->settings.radio.frequency_hz = (uint32_t)khz * 1000;
    view_dispatcher_send_custom_event(app->view_dispatcher, 0);
}

void lora_scene_freq_on_enter(void* context) {
    LoraApp* app = context;
    number_input_set_header_text(app->number_input, "Frequency in kHz");
    number_input_set_result_callback(
        app->number_input,
        freq_callback,
        app,
        app->settings.radio.frequency_hz / 1000,
        150000,
        960000);
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewNumberInput);
}

bool lora_scene_freq_on_event(void* context, SceneManagerEvent event) {
    LoraApp* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    scene_manager_previous_scene(app->scene_manager);
    return true;
}

void lora_scene_freq_on_exit(void* context) {
    UNUSED(context);
}
