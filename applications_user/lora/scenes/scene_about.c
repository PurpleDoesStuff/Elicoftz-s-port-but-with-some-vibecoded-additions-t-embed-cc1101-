#include "../lora_app_i.h"

static const char* about_text = "Qwiic x2 wiring (default)\n"
                                "SCK  -> IO18 (I2C port)\n"
                                "MOSI -> IO8  (I2C port)\n"
                                "NSS  -> IO43 (UART port)\n"
                                "MISO -> IO44 (UART port)\n"
                                "3V3 and GND from either\n"
                                "RST, BUSY: not needed\n\n"
                                "SPI Bus wiring\n"
                                "SCK 11, MOSI 9, MISO 10,\n"
                                "NSS 43. Needs access to\n"
                                "the board SPI lines.\n\n"
                                "Attach an antenna before\n"
                                "sending. Use 3.3V modules.\n"
                                "Follow local radio rules\n"
                                "for frequency and power.\n\n"
                                "No SX1262 TX/RX? Try\n"
                                "TCXO 1.8V, or DIO2 SW.";

void lora_scene_about_on_enter(void* context) {
    LoraApp* app = context;
    text_box_set_text(app->text_box, about_text);
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewTextBox);
}

bool lora_scene_about_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void lora_scene_about_on_exit(void* context) {
    LoraApp* app = context;
    text_box_reset(app->text_box);
}
