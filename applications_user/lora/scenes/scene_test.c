#include "../lora_app_i.h"

#include <stdio.h>

void lora_scene_test_on_enter(void* context) {
    LoraApp* app = context;
    const char* error = NULL;
    LoraPort* port = lora_port_open(&app->settings, &error);
    if(!port) {
        lora_app_show_message(app, "Test Failed", error);
        return;
    }
    char text[48];
    snprintf(text, sizeof(text), "%s detected", lora_radio_chip_name(lora_port_radio(port)->chip));
    lora_port_close(port);
    lora_app_show_message(app, "Test OK", text);
}

bool lora_scene_test_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void lora_scene_test_on_exit(void* context) {
    LoraApp* app = context;
    widget_reset(app->widget);
}
