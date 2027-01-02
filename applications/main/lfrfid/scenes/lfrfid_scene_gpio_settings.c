#include "../lfrfid_i.h"

static uint8_t lfrfid_scene_gpio_settings_gpio_index(uint8_t gpio) {
    size_t count = 0;
    const uint8_t* pins = furi_hal_rfid_selectable_gpios(&count);

    for(size_t i = 0; i < count; i++) {
        if(pins[i] == gpio) return (uint8_t)i;
    }

    return 0;
}

static void lfrfid_scene_gpio_settings_rx_changed(VariableItem* item) {
    const uint8_t index = variable_item_get_current_value_index(item);
    size_t count = 0;
    const uint8_t* pins = furi_hal_rfid_selectable_gpios(&count);
    if(index >= count) return;

    const uint8_t gpio = pins[index];
    if(furi_hal_rfid_set_rx_gpio(gpio)) {
        variable_item_set_current_value_text(item, furi_hal_infrared_gpio_label(gpio));
    } else {
        const uint8_t current_gpio = furi_hal_rfid_get_rx_gpio();
        variable_item_set_current_value_index(
            item, lfrfid_scene_gpio_settings_gpio_index(current_gpio));
        variable_item_set_current_value_text(
            item, furi_hal_infrared_gpio_label(current_gpio));
        FURI_LOG_E("LFRFID", "Unable to apply RFID RX GPIO %u", gpio);
    }
}

/* The coil picker has one extra value past the real GPIOs, at index `count`,
 * meaning "None" -- no coil configured, which is also the default and is
 * what keeps Emulate hidden (see furi_hal_rfid_is_emulate_supported()). */
static void lfrfid_scene_gpio_settings_coil_changed(VariableItem* item) {
    const uint8_t index = variable_item_get_current_value_index(item);
    size_t count = 0;
    const uint8_t* pins = furi_hal_rfid_selectable_gpios(&count);

    const uint8_t gpio = (index < count) ? pins[index] : FURI_HAL_RFID_GPIO_UNSET;
    if(furi_hal_rfid_set_coil_gpio(gpio)) {
        variable_item_set_current_value_text(
            item, gpio == FURI_HAL_RFID_GPIO_UNSET ? "None" : furi_hal_infrared_gpio_label(gpio));
    } else {
        const uint8_t current_gpio = furi_hal_rfid_get_coil_gpio();
        variable_item_set_current_value_index(
            item,
            current_gpio == FURI_HAL_RFID_GPIO_UNSET
                ? count
                : lfrfid_scene_gpio_settings_gpio_index(current_gpio));
        variable_item_set_current_value_text(
            item,
            current_gpio == FURI_HAL_RFID_GPIO_UNSET ? "None"
                                                      : furi_hal_infrared_gpio_label(current_gpio));
        FURI_LOG_E("LFRFID", "Unable to apply RFID coil GPIO %u", gpio);
    }
}

void lfrfid_scene_gpio_settings_on_enter(void* context) {
    LfRfid* app = context;
    size_t count = 0;
    const uint8_t* pins = furi_hal_rfid_selectable_gpios(&count);
    const uint8_t current_gpio = furi_hal_rfid_get_rx_gpio();

    furi_assert(count > 0);

    VariableItem* item = variable_item_list_add(
        app->variable_item_list,
        "RDM6300 RX GPIO",
        count,
        lfrfid_scene_gpio_settings_rx_changed,
        app);
    variable_item_set_current_value_index(
        item, lfrfid_scene_gpio_settings_gpio_index(current_gpio));
    variable_item_set_current_value_text(
        item, furi_hal_infrared_gpio_label(current_gpio));

    // Emulate is off (and Write stays off separately regardless) until a
    // coil GPIO is picked here -- needs an external coil wired through a
    // driver transistor to this pin, not a bare wire.
    const uint8_t current_coil_gpio = furi_hal_rfid_get_coil_gpio();
    VariableItem* coil_item = variable_item_list_add(
        app->variable_item_list,
        "Emulate Coil GPIO",
        count + 1,
        lfrfid_scene_gpio_settings_coil_changed,
        app);
    variable_item_set_current_value_index(
        coil_item,
        current_coil_gpio == FURI_HAL_RFID_GPIO_UNSET
            ? count
            : lfrfid_scene_gpio_settings_gpio_index(current_coil_gpio));
    variable_item_set_current_value_text(
        coil_item,
        current_coil_gpio == FURI_HAL_RFID_GPIO_UNSET ? "None"
                                                       : furi_hal_infrared_gpio_label(current_coil_gpio));

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewVariableItemList);
}

bool lfrfid_scene_gpio_settings_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void lfrfid_scene_gpio_settings_on_exit(void* context) {
    LfRfid* app = context;
    variable_item_list_reset(app->variable_item_list);
}
