#include "../lora_app_i.h"

/* List rows: wiring preset, one row per signal, then the module test. */
#define GPIO_ROW_WIRING 0
#define GPIO_ROW_TEST   (LoraPinCount + 1)

static const char* const wiring_text[LoraWiringCount] = {"Qwiic x2", "SPI Bus", "Custom"};

static uint8_t gpio_choice_index(uint8_t gpio) {
    size_t count = 0;
    const uint8_t* pins = lora_settings_pin_choices(&count);
    for(size_t i = 0; i < count; i++) {
        if(pins[i] == gpio) return i;
    }
    return 0;
}

static void gpio_wiring_callback(VariableItem* item) {
    LoraApp* app = variable_item_get_context(item);
    const uint8_t index = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, wiring_text[index]);
    lora_settings_apply_wiring(&app->settings, (LoraWiring)index);
    view_dispatcher_send_custom_event(app->view_dispatcher, GPIO_ROW_WIRING);
}

static void gpio_pin_callback(VariableItem* item) {
    LoraApp* app = variable_item_get_context(item);
    const uint8_t row = variable_item_list_get_selected_item_index(app->var_list);
    size_t count = 0;
    const uint8_t* pins = lora_settings_pin_choices(&count);
    const uint8_t index = variable_item_get_current_value_index(item);
    if(index >= count || row < 1 || row > LoraPinCount) return;

    app->settings.pins[row - 1] = pins[index];
    variable_item_set_current_value_text(item, lora_settings_pin_label(pins[index]));
    view_dispatcher_send_custom_event(app->view_dispatcher, row);
}

static void gpio_enter_callback(void* context, uint32_t index) {
    LoraApp* app = context;
    if(index == GPIO_ROW_TEST) {
        view_dispatcher_send_custom_event(app->view_dispatcher, GPIO_ROW_TEST);
    }
}

static void gpio_build(LoraApp* app, uint8_t selected) {
    VariableItemList* list = app->var_list;
    size_t count = 0;
    lora_settings_pin_choices(&count);

    VariableItem* item =
        variable_item_list_add(list, "Wiring", LoraWiringCount, gpio_wiring_callback, app);
    const LoraWiring wiring = lora_settings_get_wiring(&app->settings);
    variable_item_set_current_value_index(item, wiring);
    variable_item_set_current_value_text(item, wiring_text[wiring]);

    for(LoraPinRole role = 0; role < LoraPinCount; role++) {
        item = variable_item_list_add(
            list, lora_settings_role_name(role), count, gpio_pin_callback, app);
        variable_item_set_current_value_index(
            item, gpio_choice_index(app->settings.pins[role]));
        variable_item_set_current_value_text(
            item, lora_settings_pin_label(app->settings.pins[role]));
    }

    variable_item_list_add(list, "Test Module", 1, NULL, app);
    variable_item_list_set_enter_callback(list, gpio_enter_callback, app);
    variable_item_list_set_selected_item(list, selected);
}

void lora_scene_gpio_on_enter(void* context) {
    LoraApp* app = context;
    gpio_build(app, scene_manager_get_scene_state(app->scene_manager, LoraSceneGpio));
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewVarList);
}

bool lora_scene_gpio_on_event(void* context, SceneManagerEvent event) {
    LoraApp* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;

    scene_manager_set_scene_state(app->scene_manager, LoraSceneGpio, event.event);
    if(event.event == GPIO_ROW_TEST) {
        scene_manager_next_scene(app->scene_manager, LoraSceneTest);
    } else {
        /* A preset rewrites the pins and a pin edit may change the preset. */
        variable_item_list_reset(app->var_list);
        gpio_build(app, event.event);
    }
    return true;
}

void lora_scene_gpio_on_exit(void* context) {
    LoraApp* app = context;
    variable_item_list_reset(app->var_list);
    lora_settings_save(&app->settings);
}
