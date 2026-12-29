#pragma once

#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/scene_manager.h>
#include <gui/modules/submenu.h>
#include <gui/modules/variable_item_list.h>
#include <gui/modules/text_input.h>
#include <gui/modules/number_input.h>
#include <gui/modules/text_box.h>
#include <gui/modules/widget.h>

#include "lora_port.h"
#include "scenes/scene.h"

#define LORA_MESSAGE_SIZE 65

typedef enum {
    LoraViewSubmenu,
    LoraViewVarList,
    LoraViewTextInput,
    LoraViewNumberInput,
    LoraViewTextBox,
    LoraViewWidget,
} LoraView;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    Submenu* submenu;
    VariableItemList* var_list;
    TextInput* text_input;
    NumberInput* number_input;
    TextBox* text_box;
    Widget* widget;

    LoraSettings settings;
    LoraPort* port; /**< Only open while sending or receiving */
    char message[LORA_MESSAGE_SIZE];
    FuriString* log;
    uint32_t rx_count;
    uint32_t tx_started;
} LoraApp;

/** Replace the widget with a title and message, and show it. */
void lora_app_show_message(LoraApp* app, const char* title, const char* text);
