#include "../wifi_filter_app.h"

#define DNS_LOG_SHOW_MAX 16

static uint32_t s_last_total = 0xFFFFFFFF;

static void dns_log_render(WifiFilterApp* app) {
    WifiFilterDnsLogEntry entries[DNS_LOG_SHOW_MAX];
    uint16_t n = wifi_filter_get_recent_dns(app->wf, entries, DNS_LOG_SHOW_MAX);

    furi_string_reset(app->text_buf);
    if(n == 0) {
        furi_string_set_str(app->text_buf, "No DNS queries yet");
    } else {
        for(uint16_t i = 0; i < n; i++) {
            furi_string_cat_printf(
                app->text_buf, "%s %s\n", entries[i].blocked ? "[X]" : "[ ]", entries[i].domain);
        }
    }

    widget_reset(app->widget);
    widget_add_text_scroll_element(
        app->widget, 0, 0, 128, 64, furi_string_get_cstr(app->text_buf));
}

void wifi_filter_app_scene_dns_log_on_enter(void* context) {
    WifiFilterApp* app = context;
    s_last_total = 0xFFFFFFFF;
    dns_log_render(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, WifiFilterAppViewWidget);
}

bool wifi_filter_app_scene_dns_log_on_event(void* context, SceneManagerEvent event) {
    WifiFilterApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeTick) {
        WifiFilterStatus st;
        wifi_filter_get_status(app->wf, &st);
        if(st.dns_queries_total != s_last_total) {
            s_last_total = st.dns_queries_total;
            dns_log_render(app);
        }
        consumed = true;
    }

    return consumed;
}

void wifi_filter_app_scene_dns_log_on_exit(void* context) {
    WifiFilterApp* app = context;
    widget_reset(app->widget);
}
