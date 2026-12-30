#pragma once

/* Watches the T-Embed's OWN hotspot (not the untrusted upstream network) for:
 *   - a deauth/disassoc flood aimed at it or its clients (sniffed over the
 *     air in promiscuous mode -- a plain WIFI_EVENT_AP_STADISCONNECTED
 *     count can't see a spoofed deauth frame sent straight to a client), and
 *   - a nearby "evil twin" broadcasting the same SSID as your hotspot with
 *     a different BSSID (periodic active scan, reusing wlan_hal_scan()).
 *
 * This is a heuristic safety net, not a guarantee: a attacker who only
 * floods occasionally or spoofs convincingly can evade either check. */

#include <stdbool.h>
#include <stddef.h>
#include "wifi_filter_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*WifiFilterWatchdogAlertCb)(const char* text, void* ctx);

/* Starts watching. No-op (and returns true) if cfg->watchdog_enabled is
 * false -- the caller can flip that live and call start/stop again. */
bool wifi_filter_watchdog_start(const WifiFilterConfig* cfg, WifiFilterWatchdogAlertCb cb, void* ctx);
void wifi_filter_watchdog_stop(void);

bool wifi_filter_watchdog_has_alert(char* out_text, size_t out_size);
void wifi_filter_watchdog_clear_alert(void);

/* Call right before intentionally deauthing a client of our own (ban/kick),
 * so that self-inflicted deauth frames the sniffer observes over the air in
 * the next couple of seconds aren't mistaken for an attack. */
void wifi_filter_watchdog_note_self_deauth(void);

#ifdef __cplusplus
}
#endif
