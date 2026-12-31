#pragma once

/* Wi-Fi Filter: a persistent background service (Furi record, like RECORD_WIFI)
 * that turns the T-Embed into a filtering travel router.
 *
 *   [untrusted public WiFi] <-- STA --[T-Embed: NAT + DNS filter]-- AP --> [your devices]
 *
 * It connects upstream to a network you don't trust (hotel/airport/cafe),
 * serves its own clean hotspot for your own devices, filters/ad-blocks DNS
 * for your side, forwards your DNS lookups encrypted (DNS-over-TLS) so the
 * untrusted network can't see or tamper with them, and watches its OWN
 * hotspot for deauth floods or SSID-clone evil twins. It does not inspect,
 * log, or alter your devices' traffic beyond DNS filtering and NAT -- it is
 * explicitly NOT a MITM/interception tool.
 *
 * Runs independently of the "WiFi Filter" UI app (applications/main/wifi_filter):
 * starting it from the app, then exiting the app, leaves it running -- the
 * same background-service pattern the "wlan" app/Control Centre uses for the
 * global WiFi toggle (see components/wifi/wifi_service.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "wifi_filter_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RECORD_WIFI_FILTER "wifi_filter"

typedef struct WifiFilter WifiFilter;

typedef enum {
    WifiFilterStateIdle = 0, // not running
    WifiFilterStateConnecting, // STA associating with upstream
    WifiFilterStateCaptivePortal, // upstream needs a captive-portal login (see note below)
    WifiFilterStateActive, // STA up, hotspot up, NAT + DNS filter active
    WifiFilterStateAlert, // active, but a watchdog alert is latched
} WifiFilterRunState;

typedef struct {
    WifiFilterRunState state;
    bool hotspot_up;
    bool sta_connected;
    uint32_t sta_ip_be; // network byte order, 0 if none
    uint8_t sta_mac[6];
    uint16_t client_count;
    uint32_t dns_blocked_total;
    uint32_t dns_queries_total;
    uint64_t bytes_down_total;
    uint64_t bytes_up_total;
    uint32_t speed_down_bps; // last 1s sample
    uint32_t speed_up_bps;
    bool watchdog_alert_active;
    char watchdog_alert_text[64];
} WifiFilterStatus;

typedef struct {
    uint32_t ip_be;
    uint8_t mac[6];
    char hostname[32];
    bool whitelisted;
} WifiFilterClient;

#define WIFI_FILTER_MAX_CLIENTS_REPORTED 8

/* Allocates the service and registers RECORD_WIFI_FILTER. Call once at boot
 * (see applications/main/wifi_filter_prepare, mirroring wlan_prepare) or
 * lazily from the app on first open. Idempotent. */
void wifi_filter_srv_alloc_and_register(void);

/* Begin connecting upstream + bring up the hotspot/NAT/DNS filter using the
 * currently-saved WifiFilterConfig. Non-blocking; poll wifi_filter_get_status(). */
bool wifi_filter_start(WifiFilter* instance);

/* Tears everything down: NAPT, DNS proxy, hotspot, STA disconnect. Any
 * connected clients are dropped. */
void wifi_filter_stop(WifiFilter* instance);

bool wifi_filter_is_running(WifiFilter* instance);

void wifi_filter_get_status(WifiFilter* instance, WifiFilterStatus* out);

/* Manual override for the captive-portal helper: while true, upstream DHCP's
 * own DNS is used (so a hotel/airport login page resolves) instead of the
 * hardened DoT profile. Auto-clears once a real internet check succeeds. */
void wifi_filter_set_captive_portal_mode(WifiFilter* instance, bool enabled);
bool wifi_filter_is_captive_portal_mode(WifiFilter* instance);

/* Live config access. Setting fields that affect the hotspot/AP (SSID,
 * password, channel, hidden, max clients, gateway) while running applies
 * them by cleanly restarting just the SoftAP interface, without dropping the
 * STA/NAT/DNS state. DNS profile / blocklist changes apply immediately to
 * the next query. MAC-mode changes apply on the next STA (re)connect. */
void wifi_filter_get_config(WifiFilter* instance, WifiFilterConfig* out);
bool wifi_filter_set_config(WifiFilter* instance, const WifiFilterConfig* cfg);

/* Clients currently associated with the T-Embed's own hotspot. Returns the
 * number written into out (up to max_out). */
uint16_t wifi_filter_list_clients(
    WifiFilter* instance, WifiFilterClient* out, uint16_t max_out);

bool wifi_filter_kick_client(WifiFilter* instance, const uint8_t mac[6]);
bool wifi_filter_ban_mac(WifiFilter* instance, const uint8_t mac[6]);
bool wifi_filter_unban_mac(WifiFilter* instance, const uint8_t mac[6]);
bool wifi_filter_whitelist_mac(WifiFilter* instance, const uint8_t mac[6]);

/* Resets the persistent lifetime byte counters in /ext/wifi/wifi_filter_stats.txt
 * as well as the in-memory session counters. */
void wifi_filter_reset_data_counters(WifiFilter* instance);

/* Recent DNS query log (ring buffer, newest first). Returns number written. */
typedef struct {
    char domain[80];
    bool blocked;
} WifiFilterDnsLogEntry;
uint16_t wifi_filter_get_recent_dns(
    WifiFilter* instance, WifiFilterDnsLogEntry* out, uint16_t max_out);

/* One-tap block/allow of a domain from the log: appends/removes a line in
 * /ext/wifi/adblock_hosts.txt and updates the live PSRAM blocklist. */
bool wifi_filter_block_domain(WifiFilter* instance, const char* domain);
bool wifi_filter_allow_domain(WifiFilter* instance, const char* domain);

/* True once an on-screen watchdog alert (deauth flood or SSID-clone evil
 * twin against the T-Embed's OWN hotspot) is latched. Cleared by
 * wifi_filter_clear_watchdog_alert(). If auto_kill_switch is set in the
 * config, forwarding is paused automatically the moment this latches. */
bool wifi_filter_has_watchdog_alert(WifiFilter* instance, char* out_text, size_t out_size);
void wifi_filter_clear_watchdog_alert(WifiFilter* instance);

#ifdef __cplusplus
}
#endif
