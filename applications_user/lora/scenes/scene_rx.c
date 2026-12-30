#include "../lora_app_i.h"

#include <inttypes.h>

#define LORA_LOG_LIMIT 2048

static void rx_show_log(LoraApp* app) {
    text_box_reset(app->text_box);
    text_box_set_focus(app->text_box, TextBoxFocusEnd);
    text_box_set_text(app->text_box, furi_string_get_cstr(app->log));
}

static void rx_append(LoraApp* app, const LoraPacket* packet) {
    FuriString* log = app->log;
    furi_string_cat_printf(
        log,
        "\n#%" PRIu32 " %ddBm SNR %d %uB\n",
        ++app->rx_count,
        packet->rssi_dbm,
        packet->snr_db,
        packet->size);

    bool text = true;
    for(size_t i = 0; i < packet->size; i++) {
        if(packet->data[i] < 0x20 || packet->data[i] > 0x7E) text = false;
    }
    for(size_t i = 0; i < packet->size; i++) {
        if(text) {
            furi_string_push_back(log, packet->data[i]);
        } else {
            furi_string_cat_printf(log, "%02X ", packet->data[i]);
        }
    }

    if(furi_string_size(log) > LORA_LOG_LIMIT) {
        furi_string_right(log, furi_string_size(log) - LORA_LOG_LIMIT);
    }
}

void lora_scene_rx_on_enter(void* context) {
    LoraApp* app = context;
    const char* error = NULL;
    app->port = lora_port_open(&app->settings, &error);
    if(!app->port) {
        lora_app_show_message(app, "LoRa Error", error);
        return;
    }

    LoraRadio* radio = lora_port_radio(app->port);
    const LoraConfig* c = &app->settings.radio;
    app->rx_count = 0;
    furi_string_printf(
        app->log,
        "%s listening\n%" PRIu32 ".%03" PRIu32 " MHz SF%u",
        lora_radio_chip_name(radio->chip),
        c->frequency_hz / 1000000,
        (c->frequency_hz / 1000) % 1000,
        c->spreading_factor);
    lora_radio_rx_start(radio);
    rx_show_log(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewTextBox);
}

bool lora_scene_rx_on_event(void* context, SceneManagerEvent event) {
    LoraApp* app = context;
    if(event.type != SceneManagerEventTypeTick || !app->port) return false;

    LoraPacket packet;
    const LoraRxResult result = lora_radio_rx_poll(lora_port_radio(app->port), &packet);
    if(result == LoraRxPacket) {
        rx_append(app, &packet);
        rx_show_log(app);
    } else if(result == LoraRxError) {
        furi_string_cat_str(app->log, "\n! CRC/header error");
        if(furi_string_size(app->log) > LORA_LOG_LIMIT) {
            furi_string_right(app->log, furi_string_size(app->log) - LORA_LOG_LIMIT);
        }
        rx_show_log(app);
    }
    return true;
}

void lora_scene_rx_on_exit(void* context) {
    LoraApp* app = context;
    lora_port_close(app->port);
    app->port = NULL;
    text_box_reset(app->text_box);
    widget_reset(app->widget);
}
