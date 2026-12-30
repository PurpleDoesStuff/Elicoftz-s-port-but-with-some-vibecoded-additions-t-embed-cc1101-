#include "wifi_filter.h"
#include "wifi_filter_config.h"
#include "wifi_filter_blocklist.h"
#include "wifi_filter_dns_profiles.h"
#include "wifi_filter_dns.h"
#include "wifi_filter_bridge.h"
#include "wifi_filter_watchdog.h"

#include <esp_http_client.h>
#include <esp_log.h>
#include <furi.h>

#include <stdlib.h>
#include <string.h>

#define TAG "WifiFilterSrv"

#define POLL_PERIOD_MS 1000
#define CONNECTIVITY_CHECK_PERIOD_MS 5000
#define CONNECTIVITY_CHECK_URL "http://connectivitycheck.gstatic.com/generate_204"
#define CONNECTIVITY_CHECK_TIMEOUT_MS 3000

struct WifiFilter {
    FuriMutex* mutex;
    WifiFilterConfig cfg;
    bool running;
    WifiFilterRunState state;

    // Captive-portal helper bookkeeping. cfg.captive_portal_manual is the
    // user's own persistent toggle; captive_auto_engaged is this service's
    // own transient guess (set the instant upstream associates, cleared the
    // moment a real-internet check succeeds) -- see poll_instance() below.
    bool captive_auto_engaged;
    bool was_sta_connected;

    char alert_text[64];
};

static WifiFilter* s_instance = NULL;

// ---------------------------------------------------------------------------
// Callbacks from the bridge / watchdog (fire on the WiFi event-loop task and
// the watchdog's own threads -- never our own service task -- so these only
// ever touch instance state behind the mutex, never block on it).

static void bridge_state_cb(bool sta_connected, bool nat_active, void* ctx) {
    UNUSED(nat_active);
    WifiFilter* wf = ctx;
    furi_mutex_acquire(wf->mutex, FuriWaitForever);
    if(sta_connected && !wf->was_sta_connected) {
        // Fresh upstream association: we don't yet know if this network
        // needs a captive-portal login, so assume it might -- pass DNS
        // through unfiltered/un-DoT'd until a real connectivity check says
        // otherwise (poll_instance()), same as the "visible mode" the user
        // asked for.
        wf->captive_auto_engaged = true;
        wifi_filter_bridge_set_captive_passthrough(true);
    }
    wf->was_sta_connected = sta_connected;
    furi_mutex_release(wf->mutex);
}

static void watchdog_alert_cb(const char* text, void* ctx) {
    WifiFilter* wf = ctx;
    furi_mutex_acquire(wf->mutex, FuriWaitForever);
    strncpy(wf->alert_text, text, sizeof(wf->alert_text) - 1);
    wf->alert_text[sizeof(wf->alert_text) - 1] = '\0';
    bool auto_kill = wf->cfg.auto_kill_switch;
    furi_mutex_release(wf->mutex);
    if(auto_kill) wifi_filter_bridge_pause_forwarding();
}

// ---------------------------------------------------------------------------

void wifi_filter_srv_alloc_and_register(void) {
    if(s_instance) return;

    WifiFilter* wf = calloc(1, sizeof(WifiFilter));
    wf->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    wifi_filter_config_load(&wf->cfg);
    wf->state = WifiFilterStateIdle;

    s_instance = wf;
    furi_record_create(RECORD_WIFI_FILTER, wf);

    wifi_filter_dns_profiles_ensure_defaults();
    wifi_filter_blocklist_init();
}

bool wifi_filter_start(WifiFilter* instance) {
    furi_assert(instance);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    WifiFilterConfig cfg = instance->cfg;
    bool already_running = instance->running;
    furi_mutex_release(instance->mutex);

    if(already_running) return true;
    if(!cfg.upstream_ssid[0] || !cfg.hotspot_ssid[0]) return false;

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->was_sta_connected = false;
    instance->captive_auto_engaged = false;
    instance->alert_text[0] = '\0';
    furi_mutex_release(instance->mutex);
    wifi_filter_bridge_set_captive_passthrough(cfg.captive_portal_manual);

    if(!wifi_filter_bridge_start(&cfg, bridge_state_cb, instance)) return false;

    wifi_filter_dns_start(&cfg);
    wifi_filter_watchdog_start(&cfg, watchdog_alert_cb, instance);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->running = true;
    instance->state = WifiFilterStateConnecting;
    furi_mutex_release(instance->mutex);
    return true;
}

void wifi_filter_stop(WifiFilter* instance) {
    furi_assert(instance);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    bool running = instance->running;
    furi_mutex_release(instance->mutex);
    if(!running) return;

    wifi_filter_watchdog_stop();
    wifi_filter_dns_stop();
    wifi_filter_bridge_stop();
    wifi_filter_watchdog_clear_alert();

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->running = false;
    instance->state = WifiFilterStateIdle;
    instance->captive_auto_engaged = false;
    instance->was_sta_connected = false;
    instance->alert_text[0] = '\0';
    furi_mutex_release(instance->mutex);
}

bool wifi_filter_is_running(WifiFilter* instance) {
    furi_assert(instance);
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    bool running = instance->running;
    furi_mutex_release(instance->mutex);
    return running;
}

void wifi_filter_get_status(WifiFilter* instance, WifiFilterStatus* out) {
    furi_assert(instance);
    furi_assert(out);
    memset(out, 0, sizeof(*out));

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    bool running = instance->running;
    furi_mutex_release(instance->mutex);

    if(!running) {
        out->state = WifiFilterStateIdle;
        return;
    }

    bool sta = wifi_filter_bridge_is_sta_connected();
    bool paused = wifi_filter_bridge_is_forwarding_paused();
    bool nat = wifi_filter_bridge_is_nat_active() && !paused;
    bool captive = wifi_filter_bridge_get_captive_passthrough();

    out->hotspot_up = running;
    out->sta_connected = sta;
    out->sta_ip_be = wifi_filter_bridge_get_sta_ip_be();
    wifi_filter_bridge_get_sta_mac(out->sta_mac);

    WifiFilterBridgeClient clients[WIFI_FILTER_MAX_CLIENTS_REPORTED];
    out->client_count = wifi_filter_bridge_list_clients(clients, WIFI_FILTER_MAX_CLIENTS_REPORTED);

    wifi_filter_dns_get_counters(&out->dns_queries_total, &out->dns_blocked_total);

    // NAPT forwards packets inside the lwIP/esp-netif kernel path, below any
    // socket this service owns, and this IDF version exposes no public
    // per-netif byte-counter API to sample from -- live bandwidth stats are
    // out of scope for this build (the user's requested scope was the
    // bridge/filter/watchdog/client-manager/MAC-spoof set, not stats), so
    // these stay at zero rather than faking a number.
    out->bytes_down_total = 0;
    out->bytes_up_total = 0;
    out->speed_down_bps = 0;
    out->speed_up_bps = 0;

    char alert[64] = {0};
    bool alert_active = wifi_filter_watchdog_has_alert(alert, sizeof(alert));
    out->watchdog_alert_active = alert_active;
    if(alert_active) {
        strncpy(out->watchdog_alert_text, alert, sizeof(out->watchdog_alert_text) - 1);
    }

    WifiFilterRunState state;
    if(alert_active) {
        state = WifiFilterStateAlert;
    } else if(!sta) {
        state = WifiFilterStateConnecting;
    } else if(captive) {
        state = WifiFilterStateCaptivePortal;
    } else if(nat) {
        state = WifiFilterStateActive;
    } else {
        state = WifiFilterStateConnecting;
    }
    out->state = state;

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->state = state;
    furi_mutex_release(instance->mutex);
}

void wifi_filter_set_captive_portal_mode(WifiFilter* instance, bool enabled) {
    furi_assert(instance);
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->cfg.captive_portal_manual = enabled;
    if(enabled) instance->captive_auto_engaged = false; // manual now owns it
    bool effective = enabled || instance->captive_auto_engaged;
    furi_mutex_release(instance->mutex);
    wifi_filter_bridge_set_captive_passthrough(effective);
}

bool wifi_filter_is_captive_portal_mode(WifiFilter* instance) {
    furi_assert(instance);
    return wifi_filter_bridge_get_captive_passthrough();
}

void wifi_filter_get_config(WifiFilter* instance, WifiFilterConfig* out) {
    furi_assert(instance);
    furi_assert(out);
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    *out = instance->cfg;
    furi_mutex_release(instance->mutex);
}

bool wifi_filter_set_config(WifiFilter* instance, const WifiFilterConfig* cfg) {
    furi_assert(instance);
    furi_assert(cfg);

    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->cfg = *cfg;
    bool running = instance->running;
    furi_mutex_release(instance->mutex);

    bool ok = wifi_filter_config_save(cfg);

    if(running) {
        // SSID/password/hidden/channel/max clients/gateway: clean SoftAP
        // restart, STA/NAT untouched. DNS profile/DoT: live, next query.
        // watchdog_enabled / MAC mode: next (re)start, per wifi_filter.h.
        wifi_filter_bridge_apply_hotspot_config(cfg);
        wifi_filter_dns_set_config(cfg);
    }
    return ok;
}

uint16_t wifi_filter_list_clients(WifiFilter* instance, WifiFilterClient* out, uint16_t max_out) {
    furi_assert(instance);
    if(!out || max_out == 0) return 0;

    uint16_t cap = max_out < WIFI_FILTER_MAX_CLIENTS_REPORTED ? max_out :
                                                                 WIFI_FILTER_MAX_CLIENTS_REPORTED;
    WifiFilterBridgeClient tmp[WIFI_FILTER_MAX_CLIENTS_REPORTED];
    uint16_t n = wifi_filter_bridge_list_clients(tmp, cap);
    for(uint16_t i = 0; i < n; i++) {
        out[i].ip_be = tmp[i].ip_be;
        memcpy(out[i].mac, tmp[i].mac, 6);
        strncpy(out[i].hostname, tmp[i].hostname, sizeof(out[i].hostname) - 1);
        out[i].hostname[sizeof(out[i].hostname) - 1] = '\0';
        out[i].whitelisted = wifi_filter_bridge_is_whitelisted(tmp[i].mac);
    }
    return n;
}

bool wifi_filter_kick_client(WifiFilter* instance, const uint8_t mac[6]) {
    UNUSED(instance);
    return wifi_filter_bridge_kick(mac);
}

bool wifi_filter_ban_mac(WifiFilter* instance, const uint8_t mac[6]) {
    UNUSED(instance);
    return wifi_filter_bridge_ban_mac(mac);
}

bool wifi_filter_unban_mac(WifiFilter* instance, const uint8_t mac[6]) {
    UNUSED(instance);
    return wifi_filter_bridge_unban_mac(mac);
}

bool wifi_filter_whitelist_mac(WifiFilter* instance, const uint8_t mac[6]) {
    UNUSED(instance);
    return wifi_filter_bridge_whitelist_mac(mac);
}

void wifi_filter_reset_data_counters(WifiFilter* instance) {
    UNUSED(instance);
    wifi_filter_dns_reset_counters();
    // Byte/speed totals are always zero today (see wifi_filter_get_status) --
    // nothing else to reset yet.
}

uint16_t wifi_filter_get_recent_dns(
    WifiFilter* instance, WifiFilterDnsLogEntry* out, uint16_t max_out) {
    UNUSED(instance);
    return wifi_filter_dns_get_recent(out, max_out);
}

bool wifi_filter_block_domain(WifiFilter* instance, const char* domain) {
    UNUSED(instance);
    return wifi_filter_blocklist_add_domain(domain);
}

bool wifi_filter_allow_domain(WifiFilter* instance, const char* domain) {
    UNUSED(instance);
    return wifi_filter_blocklist_remove_domain(domain);
}

bool wifi_filter_has_watchdog_alert(WifiFilter* instance, char* out_text, size_t out_size) {
    UNUSED(instance);
    return wifi_filter_watchdog_has_alert(out_text, out_size);
}

void wifi_filter_clear_watchdog_alert(WifiFilter* instance) {
    furi_assert(instance);
    wifi_filter_watchdog_clear_alert();
    furi_mutex_acquire(instance->mutex, FuriWaitForever);
    instance->alert_text[0] = '\0';
    furi_mutex_release(instance->mutex);
}

// ---------------------------------------------------------------------------
// Captive-portal helper: periodic real-internet check so an auto-engaged
// passthrough (see bridge_state_cb above) reverts to the filtered/DoT
// resolver on its own once the portal's login is actually done, without
// requiring the user to remember to flip the manual toggle back off.
// Deliberately disables redirect-following and checks for exactly 204 --
// a captive portal answers this well-known probe URL with a redirect or a
// 200 page of its own, never a bare 204.

static bool check_real_internet(void) {
    esp_http_client_config_t config = {
        .url = CONNECTIVITY_CHECK_URL,
        .method = HTTP_METHOD_GET,
        .timeout_ms = CONNECTIVITY_CHECK_TIMEOUT_MS,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if(!client) return false;

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    return err == ESP_OK && status == 204;
}

static void poll_instance(WifiFilter* wf) {
    furi_mutex_acquire(wf->mutex, FuriWaitForever);
    bool running = wf->running;
    bool auto_engaged = wf->captive_auto_engaged;
    bool manual = wf->cfg.captive_portal_manual;
    furi_mutex_release(wf->mutex);

    if(!running || manual || !auto_engaged) return;
    if(!wifi_filter_bridge_is_sta_connected()) return;

    if(check_real_internet()) {
        furi_mutex_acquire(wf->mutex, FuriWaitForever);
        wf->captive_auto_engaged = false;
        furi_mutex_release(wf->mutex);
        wifi_filter_bridge_set_captive_passthrough(false);
        ESP_LOGI(TAG, "captive-portal helper: real internet confirmed, reverting to filtered DNS");
    }
}

// ---------------------------------------------------------------------------
// Service entry point (applications/main/wifi_filter_prepare's SERVICE-type
// manifest, started at boot by the loader like components/wifi's "wifi"
// service). Owns no dedicated message queue -- every public call above just
// takes instance->mutex directly, matching the rest of this component's
// style -- so this loop is purely the background housekeeping: an optional
// boot-time auto-start, and the periodic captive-portal recheck.

int32_t wifi_filter_srv(void* p) {
    UNUSED(p);
    wifi_filter_srv_alloc_and_register();
    WifiFilter* wf = s_instance;

    if(wf->cfg.auto_start && wf->cfg.upstream_ssid[0]) {
        wifi_filter_start(wf);
    }

    uint32_t since_check_ms = 0;
    while(1) {
        furi_delay_ms(POLL_PERIOD_MS);
        since_check_ms += POLL_PERIOD_MS;
        if(since_check_ms >= CONNECTIVITY_CHECK_PERIOD_MS) {
            since_check_ms = 0;
            poll_instance(wf);
        }
    }

    return 0;
}
