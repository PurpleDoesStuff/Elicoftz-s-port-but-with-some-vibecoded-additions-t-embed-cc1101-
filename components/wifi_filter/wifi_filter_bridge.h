#pragma once

/* STA + SoftAP + NAPT bring-up for Wi-Fi Filter: connects upstream to the
 * untrusted network, serves a fully-customizable hotspot for your own
 * devices, and NATs between them. Modeled on
 * applications/main/wlan_app/wlan_evil_portal_bridge.c's proven APSTA/NAPT
 * sequencing, but self-contained -- no captive-portal page, no credential
 * capture, no DNS hijack. All esp_wifi_* mutation runs on the shared WiFi
 * worker (wlan_hal_run_in_worker), per that module's documented constraint.
 *
 * Also owns the T-Embed's OWN SoftAP client list (for the client manager)
 * and applies the "upstream DHCP DNS" pass-through used by the captive-
 * portal helper. Deauth-flood / evil-twin watchdogging lives in
 * wifi_filter_watchdog.h, which calls back into this module to read the
 * AP's own BSSID/channel and to pause/resume NAPT for the auto-kill-switch. */

#include <stdbool.h>
#include <stdint.h>
#include "wifi_filter_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t ip_be;
    uint8_t mac[6];
    char hostname[32];
} WifiFilterBridgeClient;

typedef void (*WifiFilterBridgeStateCb)(bool sta_connected, bool nat_active, void* ctx);

/* Starts (or restarts, if already running) STA connect to cfg->upstream_ssid
 * (password from /ext/wifi/<ssid>.txt) + the configured hotspot. Suspends
 * the normal "wlan" app's WiFi ownership for the duration -- this app takes
 * the radio, same as Evil Portal does. Non-blocking (connect is async);
 * cb fires on every STA/NAT state transition. */
bool wifi_filter_bridge_start(const WifiFilterConfig* cfg, WifiFilterBridgeStateCb cb, void* ctx);

/* Applies hotspot-only changes (SSID/password/hidden/channel/max
 * clients/gateway) to an already-running bridge by cleanly restarting just
 * the SoftAP interface -- the STA/NAT state is untouched. */
bool wifi_filter_bridge_apply_hotspot_config(const WifiFilterConfig* cfg);

void wifi_filter_bridge_stop(void);
bool wifi_filter_bridge_is_sta_connected(void);
bool wifi_filter_bridge_is_nat_active(void);
uint32_t wifi_filter_bridge_get_sta_ip_be(void);
bool wifi_filter_bridge_get_sta_mac(uint8_t out[6]);

/* Upstream's own DHCP-provided DNS server (network byte order, 0 if not yet
 * known). Used only by the captive-portal passthrough path in
 * wifi_filter_dns.c -- the DNS filter proxy otherwise never consults it. */
uint32_t wifi_filter_bridge_get_upstream_dns_be(void);

/* Own-AP info for the watchdog's evil-twin check. */
bool wifi_filter_bridge_get_ap_bssid(uint8_t out[6]);
uint8_t wifi_filter_bridge_get_ap_channel(void);

/* Auto-kill-switch hook: pauses/resumes forwarding (NAPT) without tearing
 * down the hotspot or dropping the STA link, so the UI can keep showing
 * status and the user can resume once satisfied it's a false alarm. */
void wifi_filter_bridge_pause_forwarding(void);
void wifi_filter_bridge_resume_forwarding(void);
bool wifi_filter_bridge_is_forwarding_paused(void);

/* Captive-portal helper: route the AP's DHCP-advertised DNS to the
 * upstream's own DHCP-provided DNS server (so a login/terms page resolves)
 * instead of our filtered resolver. The DNS proxy module checks this flag
 * to decide whether to pass queries straight through unfiltered. */
void wifi_filter_bridge_set_captive_passthrough(bool enabled);
bool wifi_filter_bridge_get_captive_passthrough(void);

/* Own-hotspot client manager. */
uint16_t wifi_filter_bridge_list_clients(WifiFilterBridgeClient* out, uint16_t max_out);
bool wifi_filter_bridge_kick(const uint8_t mac[6]);

/* MAC ban/whitelist persisted to /ext/wifi/wifi_filter_mac_ban.txt and
 * wifi_filter_mac_allow.txt. A banned MAC is deauthed immediately and
 * refused on the next association attempt (checked on WIFI_EVENT_AP_STACONNECTED).
 * Whitelist-only mode additionally refuses any MAC not in the allow list. */
bool wifi_filter_bridge_ban_mac(const uint8_t mac[6]);
bool wifi_filter_bridge_unban_mac(const uint8_t mac[6]);
bool wifi_filter_bridge_whitelist_mac(const uint8_t mac[6]);
bool wifi_filter_bridge_is_whitelisted(const uint8_t mac[6]);

#ifdef __cplusplus
}
#endif
