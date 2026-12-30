#include "../wifi_filter_app.h"

#include <stdio.h>

#define STATUS_EVENT_CLEAR_ALERT 1
#define STATUS_EVENT_TOGGLE_CAPTIVE 2

static void status_button_cb(GuiButtonType result, InputType type, void* context) {
    WifiFilterApp* app = context;
    if(type != InputTypeShort) return;
    if(result == GuiButtonTypeCenter) {
        view_dispatcher_send_custom_event(app->view_dispatcher, STATUS_EVENT_CLEAR_ALERT);
    } else if(result == GuiButtonTypeLeft) {
        view_dispatcher_send_custom_event(app->view_dispatcher, STATUS_EVENT_TOGGLE_CAPTIVE);
    }
}

static void status_render(WifiFilterApp* app) {
    Widget* w = app->widget;
    widget_reset(w);

    WifiFilterStatus st;
    wifi_filter_get_status(app->wf, &st);

    const char* state_text;
    switch(st.state) {
    case WifiFilterStateIdle:
        state_text = "Idle";
        break;
    case WifiFilterStateConnecting:
        state_text = "Connecting...";
        break;
    case WifiFilterStateCaptivePortal:
        state_text = "Captive portal";
        break;
    case WifiFilterStateActive:
        state_text = "Active - filtering";
        break;
    case WifiFilterStateAlert:
        state_text = "ALERT";
        break;
    default:
        state_text = "?";
        break;
    }
    widget_add_string_element(w, 64, 2, AlignCenter, AlignTop, FontPrimary, state_text);

    char line[64];
    if(st.sta_connected) {
        uint32_t ip = st.sta_ip_be; // network byte order
        snprintf(
            line, sizeof(line), "IP: %u.%u.%u.%u", (unsigned)(ip & 0xff),
            (unsigned)((ip >> 8) & 0xff), (unsigned)((ip >> 16) & 0xff),
            (unsigned)((ip >> 24) & 0xff));
    } else {
        snprintf(line, sizeof(line), "Upstream: not connected");
    }
    widget_add_string_element(w, 64, 16, AlignCenter, AlignTop, FontSecondary, line);

    snprintf(line, sizeof(line), "Hotspot clients: %u", (unsigned)st.client_count);
    widget_add_string_element(w, 64, 28, AlignCenter, AlignTop, FontSecondary, line);

    snprintf(
        line, sizeof(line), "DNS blocked: %lu / %lu", (unsigned long)st.dns_blocked_total,
        (unsigned long)st.dns_queries_total);
    widget_add_string_element(w, 64, 40, AlignCenter, AlignTop, FontSecondary, line);

    if(st.watchdog_alert_active) {
        widget_add_string_element(
            w, 64, 52, AlignCenter, AlignTop, FontPrimary, st.watchdog_alert_text);
        widget_add_button_element(w, GuiButtonTypeCenter, "Clear", status_button_cb, app);
    } else {
        bool captive = wifi_filter_is_captive_portal_mode(app->wf);
        snprintf(line, sizeof(line), "Captive mode: %s", captive ? "ON" : "OFF");
        widget_add_string_element(w, 64, 52, AlignCenter, AlignTop, FontSecondary, line);
        widget_add_button_element(w, GuiButtonTypeLeft, "Toggle", status_button_cb, app);
    }
}

void wifi_filter_app_scene_status_on_enter(void* context) {
    WifiFilterApp* app = context;
    status_render(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, WifiFilterAppViewWidget);
}

bool wifi_filter_app_scene_status_on_event(void* context, SceneManagerEvent event) {
    WifiFilterApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == STATUS_EVENT_CLEAR_ALERT) {
            wifi_filter_clear_watchdog_alert(app->wf);
        } else if(event.event == STATUS_EVENT_TOGGLE_CAPTIVE) {
            wifi_filter_set_captive_portal_mode(
                app->wf, !wifi_filter_is_captive_portal_mode(app->wf));
        }
        status_render(app);
        consumed = true;
    } else if(event.type == SceneManagerEventTypeTick) {
        status_render(app);
        consumed = true;
    }

    return consumed;
}

void wifi_filter_app_scene_status_on_exit(void* context) {
    WifiFilterApp* app = context;
    widget_reset(app->widget);
}
