#include "../lora_app_i.h"

typedef enum {
    StartReceive,
    StartSend,
    StartRadio,
    StartGpio,
    StartAbout,
} StartIndex;

static void start_callback(void* context, uint32_t index) {
    LoraApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

void lora_scene_start_on_enter(void* context) {
    LoraApp* app = context;
    Submenu* submenu = app->submenu;

    submenu_set_header(submenu, "LoRa");
    submenu_add_item(submenu, "Receive", StartReceive, start_callback, app);
    submenu_add_item(submenu, "Send Message", StartSend, start_callback, app);
    submenu_add_item(submenu, "Radio Settings", StartRadio, start_callback, app);
    submenu_add_item(submenu, "GPIO Settings", StartGpio, start_callback, app);
    submenu_add_item(submenu, "About / Wiring", StartAbout, start_callback, app);
    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(app->scene_manager, LoraSceneStart));
    view_dispatcher_switch_to_view(app->view_dispatcher, LoraViewSubmenu);
}

bool lora_scene_start_on_event(void* context, SceneManagerEvent event) {
    LoraApp* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;

    static const LoraScene targets[] = {
        [StartReceive] = LoraSceneRx,
        [StartSend] = LoraSceneTxInput,
        [StartRadio] = LoraSceneRadio,
        [StartGpio] = LoraSceneGpio,
        [StartAbout] = LoraSceneAbout,
    };
    if(event.event >= COUNT_OF(targets)) return false;
    scene_manager_set_scene_state(app->scene_manager, LoraSceneStart, event.event);
    scene_manager_next_scene(app->scene_manager, targets[event.event]);
    return true;
}

void lora_scene_start_on_exit(void* context) {
    LoraApp* app = context;
    submenu_reset(app->submenu);
}
