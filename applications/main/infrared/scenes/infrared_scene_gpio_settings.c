#include "../infrared_app_i.h"

#include <stdio.h>

/* "Qwiic" replaces Flipper's real "2 (A7)" external-pin label -- this ESP32
 * port has no such pin, and repurposes the same enum slot to route IR TX/RX
 * through the bottom Qwiic connector (GPIO 43/44) instead, see
 * furi_hal_infrared.c's furi_hal_infrared_set_tx_output().
 * "Selected" uses the IR TX and IR RX GPIOs chosen below. */
static const char* infrared_scene_gpio_settings_pin_text[] = {
    "Selected",
    "Qwiic (43/44)",
    "Detect",
};

static const char* infrared_scene_gpio_settings_otg_text[] = {
    "OFF",
    "ON",
};

static char infrared_scene_gpio_settings_tx_gpio_text[16];
static char infrared_scene_gpio_settings_rx_gpio_text[16];

static uint8_t infrared_scene_gpio_settings_gpio_index(uint8_t gpio) {
    size_t count = 0;
    const uint8_t* pins = furi_hal_infrared_selectable_gpios(&count);
    for(size_t i = 0; i < count; i++) {
        if(pins[i] == gpio) return (uint8_t)i;
    }
    return 0;
}

static void infrared_scene_gpio_settings_pin_change_callback(VariableItem* item) {
    InfraredApp* infrared = variable_item_get_context(item);
    const uint8_t index = variable_item_get_current_value_index(item);

    variable_item_set_current_value_text(item, infrared_scene_gpio_settings_pin_text[index]);
    view_dispatcher_send_custom_event(
        infrared->view_dispatcher,
        infrared_custom_event_pack(InfraredCustomEventTypeGpioTxPinChanged, index));
}

static void infrared_scene_gpio_settings_tx_gpio_change_callback(VariableItem* item) {
    InfraredApp* infrared = variable_item_get_context(item);
    const uint8_t index = variable_item_get_current_value_index(item);
    size_t count = 0;
    const uint8_t* pins = furi_hal_infrared_selectable_gpios(&count);
    if(index >= count) return;

    variable_item_set_current_value_text(item, furi_hal_infrared_gpio_label(pins[index]));
    view_dispatcher_send_custom_event(
        infrared->view_dispatcher,
        infrared_custom_event_pack(InfraredCustomEventTypeGpioTxGpioChanged, pins[index]));
}

static void infrared_scene_gpio_settings_rx_gpio_change_callback(VariableItem* item) {
    InfraredApp* infrared = variable_item_get_context(item);
    const uint8_t index = variable_item_get_current_value_index(item);
    size_t count = 0;
    const uint8_t* pins = furi_hal_infrared_selectable_gpios(&count);
    if(index >= count) return;

    variable_item_set_current_value_text(item, furi_hal_infrared_gpio_label(pins[index]));
    view_dispatcher_send_custom_event(
        infrared->view_dispatcher,
        infrared_custom_event_pack(InfraredCustomEventTypeGpioRxGpioChanged, pins[index]));
}

static void infrared_scene_gpio_settings_otg_change_callback(VariableItem* item) {
    InfraredApp* infrared = variable_item_get_context(item);
    const uint8_t index = variable_item_get_current_value_index(item);

    variable_item_set_current_value_text(item, infrared_scene_gpio_settings_otg_text[index]);
    view_dispatcher_send_custom_event(
        infrared->view_dispatcher,
        infrared_custom_event_pack(InfraredCustomEventTypeGpioOtgChanged, index));
}

static void infrared_scene_gpio_settings_init(InfraredApp* infrared) {
    VariableItemList* var_item_list = infrared->var_item_list;
    VariableItem* item;
    uint8_t value_index;
    size_t gpio_count = 0;
    const uint8_t tx_gpio = furi_hal_infrared_get_custom_tx_gpio();
    const uint8_t rx_gpio = furi_hal_infrared_get_custom_rx_gpio();

    furi_hal_infrared_selectable_gpios(&gpio_count);

    item = variable_item_list_add(
        var_item_list,
        "Signal Output",
        COUNT_OF(infrared_scene_gpio_settings_pin_text),
        infrared_scene_gpio_settings_pin_change_callback,
        infrared);

    value_index = infrared->app_state.tx_pin;
    if(value_index >= COUNT_OF(infrared_scene_gpio_settings_pin_text)) {
        value_index = 0;
    }
    variable_item_set_current_value_index(item, value_index);
    variable_item_set_current_value_text(item, infrared_scene_gpio_settings_pin_text[value_index]);

    item = variable_item_list_add(
        var_item_list,
        "IR TX Pin",
        gpio_count,
        infrared_scene_gpio_settings_tx_gpio_change_callback,
        infrared);
    value_index = infrared_scene_gpio_settings_gpio_index(tx_gpio);
    variable_item_set_current_value_index(item, value_index);
    snprintf(
        infrared_scene_gpio_settings_tx_gpio_text,
        sizeof(infrared_scene_gpio_settings_tx_gpio_text),
        "%s",
        furi_hal_infrared_gpio_label(tx_gpio));
    variable_item_set_current_value_text(item, infrared_scene_gpio_settings_tx_gpio_text);

    item = variable_item_list_add(
        var_item_list,
        "IR RX Pin",
        gpio_count,
        infrared_scene_gpio_settings_rx_gpio_change_callback,
        infrared);
    value_index = infrared_scene_gpio_settings_gpio_index(rx_gpio);
    variable_item_set_current_value_index(item, value_index);
    snprintf(
        infrared_scene_gpio_settings_rx_gpio_text,
        sizeof(infrared_scene_gpio_settings_rx_gpio_text),
        "%s",
        furi_hal_infrared_gpio_label(rx_gpio));
    variable_item_set_current_value_text(item, infrared_scene_gpio_settings_rx_gpio_text);

    item = variable_item_list_add(
        var_item_list,
        "5V on GPIO",
        COUNT_OF(infrared_scene_gpio_settings_otg_text),
        infrared_scene_gpio_settings_otg_change_callback,
        infrared);

    if(infrared->app_state.tx_pin < FuriHalInfraredTxPinMax) {
        value_index = infrared->app_state.is_otg_enabled;
        variable_item_set_current_value_index(item, value_index);
        variable_item_set_current_value_text(
            item, infrared_scene_gpio_settings_otg_text[value_index]);
    } else {
        variable_item_set_values_count(item, 1);
        variable_item_set_current_value_index(item, 0);
        variable_item_set_current_value_text(item, "Auto");
    }
}

void infrared_scene_gpio_settings_on_enter(void* context) {
    InfraredApp* infrared = context;
    infrared_scene_gpio_settings_init(infrared);
    view_dispatcher_switch_to_view(infrared->view_dispatcher, InfraredViewVariableList);
}

bool infrared_scene_gpio_settings_on_event(void* context, SceneManagerEvent event) {
    bool consumed = false;

    InfraredApp* infrared = context;

    if(event.type == SceneManagerEventTypeCustom) {
        const uint16_t custom_event_type = infrared_custom_event_get_type(event.event);
        const uint16_t custom_event_value = infrared_custom_event_get_value(event.event);

        if(custom_event_type == InfraredCustomEventTypeGpioTxPinChanged) {
            infrared_set_tx_pin(infrared, custom_event_value);
            variable_item_list_reset(infrared->var_item_list);
            infrared_scene_gpio_settings_init(infrared);
        } else if(custom_event_type == InfraredCustomEventTypeGpioTxGpioChanged) {
            if(furi_hal_infrared_set_custom_tx_gpio((uint8_t)custom_event_value)) {
                infrared_set_tx_pin(infrared, FuriHalInfraredTxPinInternal);
            }
            variable_item_list_reset(infrared->var_item_list);
            infrared_scene_gpio_settings_init(infrared);
        } else if(custom_event_type == InfraredCustomEventTypeGpioRxGpioChanged) {
            if(furi_hal_infrared_set_custom_rx_gpio((uint8_t)custom_event_value)) {
                infrared_set_tx_pin(infrared, FuriHalInfraredTxPinInternal);
            }
            variable_item_list_reset(infrared->var_item_list);
            infrared_scene_gpio_settings_init(infrared);
        } else if(custom_event_type == InfraredCustomEventTypeGpioOtgChanged) {
            infrared_enable_otg(infrared, custom_event_value);
        }

        consumed = true;
    }

    return consumed;
}

void infrared_scene_gpio_settings_on_exit(void* context) {
    InfraredApp* infrared = context;
    variable_item_list_reset(infrared->var_item_list);
    infrared_save_settings(infrared);
}
