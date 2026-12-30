#include "../lora_app_i.h"

#include <string.h>

/* Longest possible message at SF12 / 62.5 kHz is well under this. */
#define LORA_TX_TIMEOUT_MS 20000

static void tx_button_callback(GuiButtonType button, InputType type, void* context) {
    LoraApp* app = context;
    if(button == GuiButtonTypeCenter && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, 0);
    }
}

static void tx_finish(LoraApp* app, const char* title, const char* text) {
    lora_port_close(app->port);
    app->port = NULL;
    lora_app_show_message(app, title, text);
    widget_add_button_element(app->widget, GuiButtonTypeCenter, "Again", tx_button_callback, app);
}

static void tx_start(LoraApp* app) {
    const char* error = NULL;
    app->port = lora_port_open(&app->settings, &error);
    if(!app->port) {
        tx_finish(app, "LoRa Error", error);
        return;
    }
    if(!lora_radio_tx_start(
           lora_port_radio(app->port),
           (const uint8_t*)app->message,
           strlen(app->message))) {
        tx_finish(app, "LoRa Error", "Could not start TX\n(empty message?)");
        return;
    }
    app->tx_started = furi_get_tick();
    lora_app_show_message(app, "Sending...", app->message);
}

void lora_scene_tx_on_enter(void* context) {
    tx_start(context);
}

bool lora_scene_tx_on_event(void* context, SceneManagerEvent event) {
    LoraApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(!app->port) tx_start(app);
        return true;
    }
    if(event.type != SceneManagerEventTypeTick || !app->port) return false;

    if(lora_radio_tx_done(lora_port_radio(app->port))) {
        tx_finish(app, "Sent", app->message);
    } else if(furi_get_tick() - app->tx_started > furi_ms_to_ticks(LORA_TX_TIMEOUT_MS)) {
        tx_finish(app, "Timeout", "No TX done flag\nCheck TCXO setting");
    }
    return true;
}

void lora_scene_tx_on_exit(void* context) {
    LoraApp* app = context;
    lora_port_close(app->port);
    app->port = NULL;
    widget_reset(app->widget);
}
