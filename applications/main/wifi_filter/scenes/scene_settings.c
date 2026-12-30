#include "../wifi_filter_app.h"
#include <wifi_filter_dns_profiles.h>

#include <string.h>
#include <stdio.h>

enum SettingsIndex {
    SettingsIdxUpstreamSsid,
    SettingsIdxHotspotSsid,
    SettingsIdxHotspotPassword,
    SettingsIdxHidden,
    SettingsIdxMaxClients,
    SettingsIdxDnsProfile,
    SettingsIdxUseDot,
    SettingsIdxMacMode,
    SettingsIdxWatchdog,
    SettingsIdxAutoKill,
    SettingsIdxWhitelistMode,
    SettingsIdxAutoStart,
};

#define ON_OFF_COUNT 2
static const char* const on_off_text[ON_OFF_COUNT] = {"OFF", "ON"};

#define MAC_MODE_COUNT 2
static const char* const mac_mode_text[MAC_MODE_COUNT] = {"Real", "Random"};

#define DNS_PROFILE_MAX 8
static WifiFilterDnsProfile s_profiles[DNS_PROFILE_MAX];
static uint16_t s_profile_count = 0;

static void apply(WifiFilterApp* app) {
    wifi_filter_set_config(app->wf, &app->cfg);
}

static void settings_hidden_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.hotspot_hidden = (idx == 1);
    variable_item_set_current_value_text(item, on_off_text[idx]);
    apply(app);
}

static void settings_max_clients_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.max_clients = (uint8_t)(idx + 1);
    char text[4];
    snprintf(text, sizeof(text), "%u", (unsigned)app->cfg.max_clients);
    variable_item_set_current_value_text(item, text);
    apply(app);
}

static void settings_dns_profile_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    if(s_profile_count > 0) {
        if(idx >= s_profile_count) idx = 0;
        strncpy(app->cfg.dns_profile, s_profiles[idx].name, sizeof(app->cfg.dns_profile) - 1);
        app->cfg.dns_profile[sizeof(app->cfg.dns_profile) - 1] = '\0';
        variable_item_set_current_value_text(item, s_profiles[idx].name);
    }
    apply(app);
}

static void settings_use_dot_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.dns_use_dot = (idx == 1);
    variable_item_set_current_value_text(item, on_off_text[idx]);
    apply(app);
}

static void settings_mac_mode_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.sta_mac_mode = (idx == 1) ? WifiFilterMacRandom : WifiFilterMacDefault;
    variable_item_set_current_value_text(item, mac_mode_text[idx]);
    apply(app);
}

static void settings_watchdog_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.watchdog_enabled = (idx == 1);
    variable_item_set_current_value_text(item, on_off_text[idx]);
    apply(app);
}

static void settings_auto_kill_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.auto_kill_switch = (idx == 1);
    variable_item_set_current_value_text(item, on_off_text[idx]);
    apply(app);
}

static void settings_whitelist_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.whitelist_mode = (idx == 1);
    variable_item_set_current_value_text(item, on_off_text[idx]);
    apply(app);
}

static void settings_auto_start_cb(VariableItem* item) {
    WifiFilterApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->cfg.auto_start = (idx == 1);
    variable_item_set_current_value_text(item, on_off_text[idx]);
    apply(app);
}

static void settings_enter_cb(void* context, uint32_t index) {
    WifiFilterApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

void wifi_filter_app_scene_settings_on_enter(void* context) {
    WifiFilterApp* app = context;
    VariableItemList* list = app->variable_item_list;
    variable_item_list_reset(list);
    VariableItem* it;

    s_profile_count = wifi_filter_dns_profiles_list(s_profiles, DNS_PROFILE_MAX);

    it = variable_item_list_add(list, "Upstream SSID", 1, NULL, app);
    variable_item_set_current_value_text(
        it, app->cfg.upstream_ssid[0] ? app->cfg.upstream_ssid : "(not set)");

    it = variable_item_list_add(list, "Hotspot SSID", 1, NULL, app);
    variable_item_set_current_value_text(
        it, app->cfg.hotspot_ssid[0] ? app->cfg.hotspot_ssid : "(not set)");

    it = variable_item_list_add(list, "Hotspot Password", 1, NULL, app);
    variable_item_set_current_value_text(it, app->cfg.hotspot_password[0] ? "********" : "(open)");

    it = variable_item_list_add(list, "Hidden SSID", ON_OFF_COUNT, settings_hidden_cb, app);
    {
        uint8_t idx = app->cfg.hotspot_hidden ? 1 : 0;
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, on_off_text[idx]);
    }

    it = variable_item_list_add(list, "Max Clients", 8, settings_max_clients_cb, app);
    {
        uint8_t mc = app->cfg.max_clients;
        if(mc < 1) mc = 1;
        if(mc > 8) mc = 8;
        char text[4];
        snprintf(text, sizeof(text), "%u", (unsigned)mc);
        variable_item_set_current_value_index(it, mc - 1);
        variable_item_set_current_value_text(it, text);
    }

    it = variable_item_list_add(
        list, "DNS Profile", s_profile_count ? s_profile_count : 1, settings_dns_profile_cb, app);
    {
        uint8_t idx = 0;
        for(uint16_t i = 0; i < s_profile_count; i++) {
            if(strncmp(s_profiles[i].name, app->cfg.dns_profile, sizeof(app->cfg.dns_profile)) ==
               0) {
                idx = (uint8_t)i;
                break;
            }
        }
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, s_profile_count ? s_profiles[idx].name : "(none)");
    }

    it = variable_item_list_add(list, "DNS-over-TLS", ON_OFF_COUNT, settings_use_dot_cb, app);
    {
        uint8_t idx = app->cfg.dns_use_dot ? 1 : 0;
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, on_off_text[idx]);
    }

    it = variable_item_list_add(list, "Upstream MAC", MAC_MODE_COUNT, settings_mac_mode_cb, app);
    {
        uint8_t idx = (app->cfg.sta_mac_mode == WifiFilterMacRandom) ? 1 : 0;
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, mac_mode_text[idx]);
    }

    it = variable_item_list_add(list, "Hotspot Watchdog", ON_OFF_COUNT, settings_watchdog_cb, app);
    {
        uint8_t idx = app->cfg.watchdog_enabled ? 1 : 0;
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, on_off_text[idx]);
    }

    it = variable_item_list_add(list, "Auto Kill-Switch", ON_OFF_COUNT, settings_auto_kill_cb, app);
    {
        uint8_t idx = app->cfg.auto_kill_switch ? 1 : 0;
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, on_off_text[idx]);
    }

    it = variable_item_list_add(list, "Whitelist Only", ON_OFF_COUNT, settings_whitelist_cb, app);
    {
        uint8_t idx = app->cfg.whitelist_mode ? 1 : 0;
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, on_off_text[idx]);
    }

    it = variable_item_list_add(
        list, "Auto-Start on Boot", ON_OFF_COUNT, settings_auto_start_cb, app);
    {
        uint8_t idx = app->cfg.auto_start ? 1 : 0;
        variable_item_set_current_value_index(it, idx);
        variable_item_set_current_value_text(it, on_off_text[idx]);
    }

    variable_item_list_set_enter_callback(list, settings_enter_cb, app);
    variable_item_list_set_selected_item(
        list,
        scene_manager_get_scene_state(app->scene_manager, WifiFilterAppSceneSettings));

    view_dispatcher_switch_to_view(app->view_dispatcher, WifiFilterAppViewVariableItemList);
}

bool wifi_filter_app_scene_settings_on_event(void* context, SceneManagerEvent event) {
    WifiFilterApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        scene_manager_set_scene_state(app->scene_manager, WifiFilterAppSceneSettings, event.event);
        switch(event.event) {
        case SettingsIdxUpstreamSsid:
        case SettingsIdxHotspotSsid:
        case SettingsIdxHotspotPassword:
            scene_manager_set_scene_state(
                app->scene_manager, WifiFilterAppSceneSettingsTextInput, event.event);
            scene_manager_next_scene(app->scene_manager, WifiFilterAppSceneSettingsTextInput);
            consumed = true;
            break;
        default:
            break;
        }
    }

    return consumed;
}

void wifi_filter_app_scene_settings_on_exit(void* context) {
    WifiFilterApp* app = context;
    variable_item_list_reset(app->variable_item_list);
}
