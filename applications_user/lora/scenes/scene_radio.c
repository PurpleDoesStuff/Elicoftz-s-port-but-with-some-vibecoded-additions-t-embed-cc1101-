#include "../lora_app_i.h"

#include <inttypes.h>
#include <stdio.h>

typedef enum {
    RadioModule,
    RadioFrequency,
    RadioBandwidth,
    RadioSpreading,
    RadioCoding,
    RadioSync,
    RadioPreamble,
    RadioPower,
    RadioCrc,
    RadioTcxo,
    RadioDio2,
    RadioCount,
} RadioItem;

static const char* const module_text[] = {"Auto", "SX1262", "SX1276/RFM95"};
static const char* const bandwidth_text[] = {"62.5 kHz", "125 kHz", "250 kHz", "500 kHz"};
static const char* const coding_text[] = {"4/5", "4/6", "4/7", "4/8"};
static const char* const sync_text[] = {"Private 12", "Public 34", "Mesh 2B"};
static const uint8_t sync_values[] = {0x12, 0x34, 0x2B};
static const uint16_t preamble_values[] = {6, 8, 10, 12, 16, 32};
static const char* const off_on_text[] = {"Off", "On"};
static const char* const tcxo_text[] = {
    "Off", "1.6V", "1.7V", "1.8V", "2.2V", "2.4V", "2.7V", "3.0V", "3.3V"};
static const uint8_t power_min = 2;
static const uint8_t power_max = 22;

static uint8_t radio_values_count(RadioItem item) {
    static const uint8_t counts[RadioCount] = {
        COUNT_OF(module_text),
        1,
        COUNT_OF(bandwidth_text),
        6,
        COUNT_OF(coding_text),
        COUNT_OF(sync_text),
        COUNT_OF(preamble_values),
        0, /* power, computed below */
        2,
        COUNT_OF(tcxo_text),
        2,
    };
    return item == RadioPower ? power_max - power_min + 1 : counts[item];
}

static uint8_t radio_get_index(const LoraApp* app, RadioItem item) {
    const LoraConfig* c = &app->settings.radio;
    switch(item) {
    case RadioModule:
        return app->settings.chip;
    case RadioBandwidth:
        return c->bandwidth;
    case RadioSpreading:
        return c->spreading_factor - 7;
    case RadioCoding:
        return c->coding_rate - 5;
    case RadioSync:
        for(uint8_t i = 0; i < COUNT_OF(sync_values); i++) {
            if(sync_values[i] == c->sync_word) return i;
        }
        return 0;
    case RadioPreamble:
        for(uint8_t i = 0; i < COUNT_OF(preamble_values); i++) {
            if(preamble_values[i] == c->preamble) return i;
        }
        return 1;
    case RadioPower:
        return c->power_dbm - power_min;
    case RadioCrc:
        return c->crc;
    case RadioTcxo:
        return c->tcxo;
    case RadioDio2:
        return c->dio2_rf_switch;
    default:
        return 0;
    }
}

static void radio_set_index(LoraApp* app, RadioItem item, uint8_t index) {
    LoraConfig* c = &app->settings.radio;
    switch(item) {
    case RadioModule:
        app->settings.chip = index;
        break;
    case RadioBandwidth:
        c->bandwidth = (LoraBandwidth)index;
        break;
    case RadioSpreading:
        c->spreading_factor = index + 7;
        break;
    case RadioCoding:
        c->coding_rate = index + 5;
        break;
    case RadioSync:
        c->sync_word = sync_values[index];
        break;
    case RadioPreamble:
        c->preamble = preamble_values[index];
        break;
    case RadioPower:
        c->power_dbm = index + power_min;
        break;
    case RadioCrc:
        c->crc = index;
        break;
    case RadioTcxo:
        c->tcxo = index;
        break;
    case RadioDio2:
        c->dio2_rf_switch = index;
        break;
    default:
        break;
    }
}

static void radio_set_text(LoraApp* app, VariableItem* item, RadioItem id) {
    const uint8_t index = radio_get_index(app, id);
    const LoraConfig* c = &app->settings.radio;
    char text[16];
    const char* value = text;

    switch(id) {
    case RadioModule:
        value = module_text[index];
        break;
    case RadioFrequency:
        snprintf(
            text,
            sizeof(text),
            "%" PRIu32 ".%03" PRIu32,
            c->frequency_hz / 1000000,
            (c->frequency_hz / 1000) % 1000);
        break;
    case RadioBandwidth:
        value = bandwidth_text[index];
        break;
    case RadioSpreading:
        snprintf(text, sizeof(text), "SF%u", c->spreading_factor);
        break;
    case RadioCoding:
        value = coding_text[index];
        break;
    case RadioSync:
        value = sync_text[index];
        break;
    case RadioPreamble:
        snprintf(text, sizeof(text), "%u", c->preamble);
        break;
    case RadioPower:
        snprintf(text, sizeof(text), "%d dBm", c->power_dbm);
        break;
    case RadioCrc:
    case RadioDio2:
        value = off_on_text[index];
        break;
    case RadioTcxo:
        value = tcxo_text[index];
        break;
    default:
        value = "";
        break;
    }
    variable_item_set_current_value_text(item, value);
}

static void radio_change_callback(VariableItem* item) {
    LoraApp* app = variable_item_get_context(item);
    const RadioItem id = variable_item_list_get_selected_item_index(app->var_list);
    radio_set_index(app, id, variable_item_get_current_value_index(item));
    radio_set_text(app, item, id);
}

static void radio_enter_callback(void* context, uint32_t index) {
    LoraApp* app = context;
    if(index == RadioFrequency) {
        view_dispatcher_send_custom_event(app->view_dispatcher, index);
    }
}

void lora_scene_radio_on_enter(void* context) {
    LoraApp* app = context;
    static const char* const labels[RadioCount] = {
        "Module",
        "Freq MHz",
        "Bandwidth",
        "Spreading",
        "Coding Rate",
        "Sync Word",
        "Preamble",
        "TX Power",
        "CRC",
        "SX126x TCXO",
        "SX126x DIO2 SW",
    };

    for(RadioItem i = 0; i < RadioCount; i++) {
        VariableItem* item = variable_item_list_add(
            app->var_list, labels[i], radio_values_count(i), radio_change_callback, app);
        variable_item_set_current_value_index(item, radio_get_index(app, i));
        radio_set_text(app, item, i);
    }
    variable_item_list_set_enter_callback(app->var_list, radio_enter_callback, app);
    variable_item_list_set_selected_item(
        app->var_list, scene_manager_get_scene_state(app->scene_manager, LoraSceneRadio));
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewVarList);
}

bool lora_scene_radio_on_event(void* context, SceneManagerEvent event) {
    LoraApp* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    scene_manager_set_scene_state(app->scene_manager, LoraSceneRadio, event.event);
    scene_manager_next_scene(app->scene_manager, LoraSceneFreq);
    return true;
}

void lora_scene_radio_on_exit(void* context) {
    LoraApp* app = context;
    variable_item_list_reset(app->var_list);
    lora_settings_save(&app->settings);
}
