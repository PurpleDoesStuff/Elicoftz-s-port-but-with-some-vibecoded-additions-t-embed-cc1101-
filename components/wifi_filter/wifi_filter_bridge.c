#include "wifi_filter_bridge.h"
#include "wifi_filter_watchdog.h"
#include <wlan_hal.h>
#include <wlan_passwords.h>

#include <esp_wifi.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_log.h>
#include <esp_random.h>
#include <lwip/sockets.h> // htonl

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/stream/file_stream.h>

#include <string.h>
#include <stdio.h>

#define TAG "WifiFilterBridge"

#define MAC_LIST_MAX 32
#define MAC_BAN_PATH  "/ext/wifi/wifi_filter_mac_ban.txt"
#define MAC_ALLOW_PATH "/ext/wifi/wifi_filter_mac_allow.txt"

// Matches WifiFilterConfig.max_clients' documented 1..8 range (wifi_filter_config.h)
// and wifi_filter.h's WIFI_FILTER_MAX_CLIENTS_REPORTED -- kept as its own
// constant here so this file doesn't need to include wifi_filter.h.
#define BRIDGE_CLIENTS_MAX 8

static WifiFilterConfig s_cfg;
static bool s_cfg_valid = false;

static esp_netif_t* s_ap_netif = NULL;
static esp_netif_t* s_sta_netif = NULL;

static bool s_running = false;
static bool s_sta_connected = false;
static bool s_nat_active = false;
static bool s_forwarding_paused = false;
static bool s_captive_passthrough = false;

static uint32_t s_sta_ip_be = 0;
static uint8_t s_sta_mac[6] = {0};
static uint8_t s_ap_bssid[6] = {0};
static uint8_t s_ap_channel = 0;
static uint32_t s_upstream_dns_be = 0; // upstream's own DHCP-handed DNS server (net byte order)

static WifiFilterBridgeStateCb s_cb = NULL;
static void* s_cb_ctx = NULL;

static uint8_t s_ban_list[MAC_LIST_MAX][6];
static size_t s_ban_count = 0;
static uint8_t s_allow_list[MAC_LIST_MAX][6];
static size_t s_allow_count = 0;

// MAC -> AID for currently-associated own-hotspot clients. wifi_sta_info_t
// doesn't carry the AID on this IDF version, but WIFI_EVENT_AP_STACONNECTED /
// WIFI_EVENT_AP_STADISCONNECTED do, so we track the mapping ourselves --
// esp_wifi_deauth_sta(aid) is the only portable way to drop one station.
#define AP_CLIENT_SLOTS 12
typedef struct {
    bool used;
    uint8_t mac[6];
    uint16_t aid;
} ApClientSlot;
static ApClientSlot s_ap_clients[AP_CLIENT_SLOTS];

static void ap_clients_add(const uint8_t mac[6], uint16_t aid) {
    for(int i = 0; i < AP_CLIENT_SLOTS; i++) {
        if(s_ap_clients[i].used && memcmp(s_ap_clients[i].mac, mac, 6) == 0) {
            s_ap_clients[i].aid = aid;
            return;
        }
    }
    for(int i = 0; i < AP_CLIENT_SLOTS; i++) {
        if(!s_ap_clients[i].used) {
            s_ap_clients[i].used = true;
            memcpy(s_ap_clients[i].mac, mac, 6);
            s_ap_clients[i].aid = aid;
            return;
        }
    }
}

static void ap_clients_remove(const uint8_t mac[6]) {
    for(int i = 0; i < AP_CLIENT_SLOTS; i++) {
        if(s_ap_clients[i].used && memcmp(s_ap_clients[i].mac, mac, 6) == 0) {
            s_ap_clients[i].used = false;
        }
    }
}

static bool ap_clients_find_aid(const uint8_t mac[6], uint16_t* out_aid) {
    for(int i = 0; i < AP_CLIENT_SLOTS; i++) {
        if(s_ap_clients[i].used && memcmp(s_ap_clients[i].mac, mac, 6) == 0) {
            *out_aid = s_ap_clients[i].aid;
            return true;
        }
    }
    return false;
}

static void notify_state(void) {
    if(s_cb) s_cb(s_sta_connected, s_nat_active && !s_forwarding_paused, s_cb_ctx);
}

// ---------------------------------------------------------------------------
// MAC ban/allow list persistence ("AA:BB:CC:DD:EE:FF" one per line).

static bool mac_eq(const uint8_t a[6], const uint8_t b[6]) {
    return memcmp(a, b, 6) == 0;
}

static void load_mac_list(const char* path, uint8_t list[][6], size_t* count) {
    *count = 0;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* s = file_stream_alloc(storage);
    if(file_stream_open(s, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        FuriString* line = furi_string_alloc();
        while(*count < MAC_LIST_MAX && stream_read_line(s, line)) {
            unsigned m[6];
            if(sscanf(
                   furi_string_get_cstr(line),
                   "%x:%x:%x:%x:%x:%x",
                   &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
                for(int i = 0; i < 6; i++) list[*count][i] = (uint8_t)m[i];
                (*count)++;
            }
        }
        furi_string_free(line);
    }
    stream_free(s);
    furi_record_close(RECORD_STORAGE);
}

static bool save_mac_list(const char* path, uint8_t list[][6], size_t count) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, "/ext/wifi");
    Stream* s = file_stream_alloc(storage);
    bool ok = false;
    if(file_stream_open(s, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        for(size_t i = 0; i < count; i++) {
            stream_write_format(
                s,
                "%02x:%02x:%02x:%02x:%02x:%02x\n",
                list[i][0], list[i][1], list[i][2], list[i][3], list[i][4], list[i][5]);
        }
        ok = true;
    }
    stream_free(s);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

static bool list_contains(uint8_t list[][6], size_t count, const uint8_t mac[6]) {
    for(size_t i = 0; i < count; i++) {
        if(mac_eq(list[i], mac)) return true;
    }
    return false;
}

static bool list_add(uint8_t list[][6], size_t* count, const uint8_t mac[6]) {
    if(list_contains(list, *count, mac)) return true;
    if(*count >= MAC_LIST_MAX) return false;
    memcpy(list[*count], mac, 6);
    (*count)++;
    return true;
}

static bool list_remove(uint8_t list[][6], size_t* count, const uint8_t mac[6]) {
    for(size_t i = 0; i < *count; i++) {
        if(mac_eq(list[i], mac)) {
            memmove(&list[i], &list[i + 1], (*count - i - 1) * 6);
            (*count)--;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Event handlers. All WIFI_EVENT/IP_EVENT handling here only tracks state and
// enforces ban/whitelist; actual esp_wifi_* mutation always goes through the
// worker (wlan_hal_run_in_worker), per that module's documented constraint.

static void sta_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    UNUSED(arg);
    UNUSED(base);
    if(id == WIFI_EVENT_STA_CONNECTED) {
        ESP_LOGI(TAG, "upstream STA L2 connected");
    } else if(id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t* ev = (wifi_event_sta_disconnected_t*)data;
        ESP_LOGW(TAG, "upstream STA disconnected, reason=%u", ev ? ev->reason : 0);
        s_sta_connected = false;
        s_nat_active = false;
        s_sta_ip_be = 0;
        if(s_ap_netif) esp_netif_napt_disable(s_ap_netif);
        notify_state();
    } else if(id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t* ev = (wifi_event_ap_staconnected_t*)data;
        if(!ev) return;
        ap_clients_add(ev->mac, ev->aid);
        bool banned = list_contains(s_ban_list, s_ban_count, ev->mac);
        bool allowed = !s_cfg_valid || !s_cfg.whitelist_mode ||
                       list_contains(s_allow_list, s_allow_count, ev->mac);
        if(banned || !allowed) {
            ESP_LOGW(
                TAG,
                "refusing client %02x:%02x:%02x:%02x:%02x:%02x (banned=%d whitelist_block=%d)",
                ev->mac[0], ev->mac[1], ev->mac[2], ev->mac[3], ev->mac[4], ev->mac[5],
                banned, !allowed);
            wifi_filter_watchdog_note_self_deauth();
            esp_wifi_deauth_sta(ev->aid);
        }
    } else if(id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t* ev = (wifi_event_ap_stadisconnected_t*)data;
        if(ev) ap_clients_remove(ev->mac);
    }
}

static void ip_event_handler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    UNUSED(arg);
    UNUSED(base);
    if(id != IP_EVENT_STA_GOT_IP) return;
    ip_event_got_ip_t* ev = (ip_event_got_ip_t*)data;
    s_sta_ip_be = ev->ip_info.ip.addr;
    s_sta_connected = true;
    esp_wifi_get_mac(WIFI_IF_STA, s_sta_mac);
    ESP_LOGI(TAG, "upstream STA got IP " IPSTR, IP2STR(&ev->ip_info.ip));

    // Official softap_sta dance: stop dhcps, pass the upstream's own DNS
    // through as a fallback value (used only by the captive-portal helper;
    // the DNS filter proxy normally intercepts port 53 before this is ever
    // consulted), restart dhcps, THEN napt_enable -- see
    // wlan_evil_portal_bridge.c, same ESP-IDF softap_sta NAPT silent-no-op
    // pitfall applies here.
    if(s_ap_netif) {
        esp_netif_dns_info_t dns = {0};
        esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns);
        s_upstream_dns_be = dns.ip.u_addr.ip4.addr;
        esp_netif_dhcps_stop(s_ap_netif);
        uint8_t dhcps_offer = 0x02; // DHCPS_OFFER_DNS: offer an explicit DNS option
        esp_netif_dhcps_option(
            s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &dhcps_offer,
            sizeof(dhcps_offer));
        esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
        esp_netif_dhcps_start(s_ap_netif);

        esp_err_t napt_err = esp_netif_napt_enable(s_ap_netif);
        s_nat_active = (napt_err == ESP_OK);
        ESP_LOGI(TAG, "napt_enable=%s", esp_err_to_name(napt_err));
        if(s_forwarding_paused) esp_netif_napt_disable(s_ap_netif);
    }
    notify_state();
}

// ---------------------------------------------------------------------------
// Worker-thread bring-up (all esp_wifi_* mutation happens here).

typedef struct {
    WifiFilterConfig cfg;
} StartArgs;

static void apply_ap_config_locked(const WifiFilterConfig* cfg) {
    wifi_config_t ap_cfg = {0};
    strncpy((char*)ap_cfg.ap.ssid, cfg->hotspot_ssid, sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.ssid_len = strlen(cfg->hotspot_ssid);
    ap_cfg.ap.channel = cfg->hotspot_channel; // 0 = let esp_wifi pick/match
    ap_cfg.ap.ssid_hidden = cfg->hotspot_hidden ? 1 : 0;
    ap_cfg.ap.max_connection = cfg->max_clients ? cfg->max_clients : 4;
    ap_cfg.ap.beacon_interval = 100;
    if(cfg->hotspot_password[0] && strlen(cfg->hotspot_password) >= 8) {
        ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
        strncpy((char*)ap_cfg.ap.password, cfg->hotspot_password, sizeof(ap_cfg.ap.password) - 1);
    } else {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    esp_err_t cfg_err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    ESP_LOGI(TAG, "AP set_config('%s', ch=%u, open=%d) -> %s",
             cfg->hotspot_ssid, ap_cfg.ap.channel, ap_cfg.ap.authmode == WIFI_AUTH_OPEN,
             esp_err_to_name(cfg_err));

    esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
    bool isolate = cfg->ap_client_isolation;
    esp_wifi_set_inactive_time(WIFI_IF_AP, 300);
    (void)isolate; // AP client isolation on this IDF version is enforced via
                    // the DHCP/ARP path in the DNS/NAT layer rather than a
                    // single esp_wifi flag; see wifi_filter_dns.c.

    esp_netif_dhcps_stop(s_ap_netif);
    esp_netif_ip_info_t ip_info = {0};
    ip_info.ip.addr = htonl(cfg->gateway_ip);
    ip_info.gw.addr = htonl(cfg->gateway_ip);
    ip_info.netmask.addr = htonl(0xFFFFFF00u); // /24
    esp_err_t ip_err = esp_netif_set_ip_info(s_ap_netif, &ip_info);
    ESP_LOGI(TAG, "AP gateway set -> %s", esp_err_to_name(ip_err));
    esp_netif_dhcps_start(s_ap_netif);

    esp_wifi_get_mac(WIFI_IF_AP, s_ap_bssid);
    s_ap_channel = ap_cfg.ap.channel;
}

static void bridge_start_worker(void* arg) {
    StartArgs* a = (StartArgs*)arg;
    const WifiFilterConfig* cfg = &a->cfg;

    if(!s_sta_netif) s_sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if(!s_sta_netif) s_sta_netif = esp_netif_create_default_wifi_sta();
    if(!s_ap_netif) s_ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if(!s_ap_netif) s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t init_err = esp_wifi_init(&wcfg);
    if(init_err == ESP_ERR_WIFI_INIT_STATE) {
        ESP_LOGI(TAG, "wifi driver already initialized; sharing it");
    } else if(init_err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(init_err));
        return;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);

    esp_err_t mode_err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    ESP_LOGI(TAG, "set APSTA mode: %s", esp_err_to_name(mode_err));

    // STA MAC: only override for Random/Custom. Leaving Default alone means
    // esp_wifi uses the factory efuse MAC with no explicit call at all.
    if(cfg->sta_mac_mode == WifiFilterMacRandom) {
        uint8_t mac[6];
        esp_fill_random(mac, 6);
        mac[0] = (uint8_t)((mac[0] & 0xFC) | 0x02); // locally-administered, unicast
        esp_err_t mac_err = esp_wifi_set_mac(WIFI_IF_STA, mac);
        ESP_LOGI(TAG, "STA MAC randomized -> %02x:%02x:%02x:%02x:%02x:%02x (%s)",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], esp_err_to_name(mac_err));
    } else if(cfg->sta_mac_mode == WifiFilterMacCustom) {
        uint8_t mac[6];
        memcpy(mac, cfg->sta_mac_custom, 6);
        mac[0] = (uint8_t)((mac[0] & 0xFC) | 0x02);
        esp_err_t mac_err = esp_wifi_set_mac(WIFI_IF_STA, mac);
        ESP_LOGI(TAG, "STA MAC set to custom (%s)", esp_err_to_name(mac_err));
    }

    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, sta_event_handler);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_event_handler);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, sta_event_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_event_handler, NULL);

    apply_ap_config_locked(cfg);

    wifi_config_t sta_cfg = {0};
    strncpy((char*)sta_cfg.sta.ssid, cfg->upstream_ssid, sizeof(sta_cfg.sta.ssid) - 1);
    char password[WIFI_FILTER_PW_MAX + 1] = {0};
    wlan_password_read(cfg->upstream_ssid, password, sizeof(password));
    strncpy((char*)sta_cfg.sta.password, password, sizeof(sta_cfg.sta.password) - 1);
    esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);

    esp_err_t start_err = esp_wifi_start();
    ESP_LOGI(TAG, "esp_wifi_start: %s", esp_err_to_name(start_err));

    esp_err_t conn_err = esp_wifi_connect();
    ESP_LOGI(TAG, "esp_wifi_connect('%s'): %s", cfg->upstream_ssid, esp_err_to_name(conn_err));

    s_running = true;
}

static void bridge_apply_hotspot_worker(void* arg) {
    StartArgs* a = (StartArgs*)arg;
    apply_ap_config_locked(&a->cfg);
}

static void bridge_stop_worker(void* arg) {
    UNUSED(arg);
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, sta_event_handler);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_event_handler);
    if(s_ap_netif) esp_netif_napt_disable(s_ap_netif);
    esp_wifi_disconnect();
    esp_wifi_stop();
}

static void pause_worker(void* arg) {
    UNUSED(arg);
    if(s_ap_netif) esp_netif_napt_disable(s_ap_netif);
}

static void resume_worker(void* arg) {
    UNUSED(arg);
    if(s_ap_netif && s_nat_active) esp_netif_napt_enable(s_ap_netif);
}

// ---------------------------------------------------------------------------

bool wifi_filter_bridge_start(const WifiFilterConfig* cfg, WifiFilterBridgeStateCb cb, void* ctx) {
    if(!cfg || !cfg->upstream_ssid[0] || !cfg->hotspot_ssid[0]) return false;

    wlan_hal_ensure_worker();
    wlan_hal_suspend_user_radio(); // this app takes the radio, like Evil Portal does

    s_cfg = *cfg;
    s_cfg_valid = true;
    s_cb = cb;
    s_cb_ctx = ctx;
    s_sta_connected = false;
    s_nat_active = false;
    s_forwarding_paused = false;
    s_captive_passthrough = false;

    load_mac_list(MAC_BAN_PATH, s_ban_list, &s_ban_count);
    load_mac_list(MAC_ALLOW_PATH, s_allow_list, &s_allow_count);

    StartArgs args = {0};
    args.cfg = *cfg;
    return wlan_hal_run_in_worker(bridge_start_worker, &args);
}

bool wifi_filter_bridge_apply_hotspot_config(const WifiFilterConfig* cfg) {
    if(!s_running || !cfg) return false;
    s_cfg = *cfg;
    StartArgs args = {0};
    args.cfg = *cfg;
    return wlan_hal_run_in_worker(bridge_apply_hotspot_worker, &args);
}

void wifi_filter_bridge_stop(void) {
    if(!s_running) return;
    wlan_hal_run_in_worker(bridge_stop_worker, NULL);
    wlan_hal_resume_user_radio();
    s_running = false;
    s_sta_connected = false;
    s_nat_active = false;
    s_forwarding_paused = false;
    s_cfg_valid = false;
    memset(&s_ap_bssid, 0, sizeof(s_ap_bssid));
}

bool wifi_filter_bridge_is_sta_connected(void) {
    return s_sta_connected;
}

bool wifi_filter_bridge_is_nat_active(void) {
    return s_nat_active;
}

uint32_t wifi_filter_bridge_get_sta_ip_be(void) {
    return s_sta_ip_be;
}

uint32_t wifi_filter_bridge_get_upstream_dns_be(void) {
    return s_upstream_dns_be;
}

bool wifi_filter_bridge_get_sta_mac(uint8_t out[6]) {
    if(!s_sta_connected) return false;
    memcpy(out, s_sta_mac, 6);
    return true;
}

bool wifi_filter_bridge_get_ap_bssid(uint8_t out[6]) {
    if(!s_running) return false;
    memcpy(out, s_ap_bssid, 6);
    return true;
}

uint8_t wifi_filter_bridge_get_ap_channel(void) {
    return s_ap_channel;
}

void wifi_filter_bridge_pause_forwarding(void) {
    if(s_forwarding_paused) return;
    s_forwarding_paused = true;
    wlan_hal_run_in_worker(pause_worker, NULL);
    notify_state();
}

void wifi_filter_bridge_resume_forwarding(void) {
    if(!s_forwarding_paused) return;
    s_forwarding_paused = false;
    wlan_hal_run_in_worker(resume_worker, NULL);
    notify_state();
}

bool wifi_filter_bridge_is_forwarding_paused(void) {
    return s_forwarding_paused;
}

void wifi_filter_bridge_set_captive_passthrough(bool enabled) {
    s_captive_passthrough = enabled;
}

bool wifi_filter_bridge_get_captive_passthrough(void) {
    return s_captive_passthrough;
}

uint16_t wifi_filter_bridge_list_clients(WifiFilterBridgeClient* out, uint16_t max_out) {
    if(!s_running || !out || max_out == 0) return 0;
    wifi_sta_list_t sta_list;
    if(esp_wifi_ap_get_sta_list(&sta_list) != ESP_OK) return 0;

    uint16_t n = (uint16_t)sta_list.num;
    if(n > max_out) n = max_out;
    if(n == 0) return 0;

    // esp_netif's own public helper, not lwIP's internal dhcps_t* API (which
    // needs a handle this module doesn't have) -- fill in .mac for every
    // client up front, then one batched lookup fills in .ip for each.
    if(n > BRIDGE_CLIENTS_MAX) n = BRIDGE_CLIENTS_MAX; // bounds the stack array below
    esp_netif_pair_mac_ip_t pairs[BRIDGE_CLIENTS_MAX];
    for(uint16_t i = 0; i < n; i++) {
        memcpy(pairs[i].mac, sta_list.sta[i].mac, 6);
    }
    bool have_ips = s_ap_netif &&
                    esp_netif_dhcps_get_clients_by_mac(s_ap_netif, n, pairs) == ESP_OK;

    for(uint16_t i = 0; i < n; i++) {
        memcpy(out[i].mac, sta_list.sta[i].mac, 6);
        out[i].hostname[0] = '\0'; // ESP-IDF's dhcps doesn't expose Option-12 hostnames
        out[i].ip_be = have_ips ? pairs[i].ip.addr : 0;
    }
    return n;
}

bool wifi_filter_bridge_kick(const uint8_t mac[6]) {
    if(!s_running) return false;
    uint16_t aid;
    if(!ap_clients_find_aid(mac, &aid)) return false;
    wifi_filter_watchdog_note_self_deauth();
    return esp_wifi_deauth_sta(aid) == ESP_OK;
}

bool wifi_filter_bridge_ban_mac(const uint8_t mac[6]) {
    if(!list_add(s_ban_list, &s_ban_count, mac)) return false;
    save_mac_list(MAC_BAN_PATH, s_ban_list, s_ban_count);
    wifi_filter_bridge_kick(mac);
    return true;
}

bool wifi_filter_bridge_unban_mac(const uint8_t mac[6]) {
    list_remove(s_ban_list, &s_ban_count, mac);
    return save_mac_list(MAC_BAN_PATH, s_ban_list, s_ban_count);
}

bool wifi_filter_bridge_whitelist_mac(const uint8_t mac[6]) {
    if(!list_add(s_allow_list, &s_allow_count, mac)) return false;
    return save_mac_list(MAC_ALLOW_PATH, s_allow_list, s_allow_count);
}

bool wifi_filter_bridge_is_whitelisted(const uint8_t mac[6]) {
    return list_contains(s_allow_list, s_allow_count, mac);
}
