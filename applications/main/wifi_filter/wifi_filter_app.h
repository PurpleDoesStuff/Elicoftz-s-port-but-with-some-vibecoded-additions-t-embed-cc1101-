#pragma once

#include <furi.h>
#include <gui/gui.h>
#include <gui/scene_manager.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/widget.h>
#include <gui/modules/text_input.h>
#include <gui/modules/variable_item_list.h>

#include <wifi_filter.h>
#include <wifi_filter_config.h>

#include "scenes/scenes.h"

#define WIFI_FILTER_APP_TAG "WifiFilterApp"

typedef enum {
    WifiFilterAppViewSubmenu,
    WifiFilterAppViewWidget,
    WifiFilterAppViewTextInput,
    WifiFilterAppViewVariableItemList,
} WifiFilterAppView;

typedef struct {
    Gui* gui;
    SceneManager* scene_manager;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    Widget* widget;
    TextInput* text_input;
    VariableItemList* variable_item_list;

    WifiFilter* wf; // RECORD_WIFI_FILTER instance (service is started at boot;
                     // this app only opens the record, it never allocates it)

    // Working copy of the saved config, loaded whenever Settings is entered
    // (see scene_menu.c) and written back via wifi_filter_set_config() as
    // each field changes.
    WifiFilterConfig cfg;

    uint8_t selected_client_mac[6];
    char text_input_buf[WIFI_FILTER_PW_MAX + 1];

    FuriString* text_buf;
} WifiFilterApp;
