#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_FILTER_SSID_MAX 32
#define WIFI_FILTER_PW_MAX   63
#define WIFI_FILTER_DNS_PROFILE_NAME_MAX 31

typedef enum {
    WifiFilterMacDefault = 0, // real hardware MAC
    WifiFilterMacRandom = 1, // freshly randomized (locally-administered) each connect
    WifiFilterMacCustom = 2, // user-supplied MAC
} WifiFilterMacMode;

typedef struct {
    // Upstream (untrusted network you're joining). Password itself is not
    // stored here -- it lives in /ext/wifi/<ssid>.txt via wlan_passwords.h,
    // same as the "wlan" app, so both apps share saved credentials.
    char upstream_ssid[WIFI_FILTER_SSID_MAX + 1];

    // Your own hotspot that the T-Embed broadcasts.
    char hotspot_ssid[WIFI_FILTER_SSID_MAX + 1];
    char hotspot_password[WIFI_FILTER_PW_MAX + 1]; // empty = open (WIFI_AUTH_OPEN)
    bool hotspot_hidden;
    uint8_t hotspot_channel; // 0 = auto (match upstream's channel)
    uint8_t max_clients; // 1..8
    uint32_t gateway_ip; // host byte order, e.g. 0xC0A80401 = 192.168.4.1

    // DNS & ad-block.
    char dns_profile[WIFI_FILTER_DNS_PROFILE_NAME_MAX + 1]; // filename stem under /ext/DNS/
    bool dns_use_dot; // DNS-over-TLS to the profile's resolver when it has a hostname

    // Privacy: what MAC the STA side presents to the untrusted upstream network.
    WifiFilterMacMode sta_mac_mode;
    uint8_t sta_mac_custom[6];

    // Behavior.
    bool auto_start; // auto-connect to strongest saved network on boot
    bool auto_reconnect;
    bool whitelist_mode; // only whitelisted MACs may associate/pass traffic
    bool ap_client_isolation;

    // Own-hotspot watchdog (deauth flood / SSID-clone evil twin of YOUR OWN
    // SSID -- see components/wifi_filter/wifi_filter_watchdog.h).
    bool watchdog_enabled;
    bool auto_kill_switch; // pause forwarding the instant a watchdog alert latches

    // Captive-portal helper: manual override, also auto-engaged on detection.
    bool captive_portal_manual;
} WifiFilterConfig;

void wifi_filter_config_set_defaults(WifiFilterConfig* out);

/* Loads from /ext/wifi/wifi_filter_config.txt. Missing/corrupt file ->
 * defaults (and the defaults are written back out). Always succeeds. */
void wifi_filter_config_load(WifiFilterConfig* out);

bool wifi_filter_config_save(const WifiFilterConfig* cfg);

#ifdef __cplusplus
}
#endif
