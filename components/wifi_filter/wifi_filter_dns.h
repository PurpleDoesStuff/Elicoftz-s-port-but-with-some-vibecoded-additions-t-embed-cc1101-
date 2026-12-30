#pragma once

/* UDP:53 DNS filtering proxy for Wi-Fi Filter. Binds to the T-Embed's own
 * hotspot (bound INADDR_ANY, same as wlan_evil_portal.c's dns_task -- only
 * the AP's DHCP option tells clients to use us) and, per query:
 *
 *   1. Captive-portal passthrough (wifi_filter_bridge_get_captive_passthrough()):
 *      forwards the raw query unmodified to the upstream network's own
 *      DHCP-provided DNS server, unfiltered -- so a hotel/airport login page
 *      resolves. Nothing is blocked or encrypted in this mode.
 *   2. Otherwise: checks the queried domain against the PSRAM ad/tracker
 *      blocklist (wifi_filter_blocklist_is_blocked) and sinkholes it
 *      (NXDOMAIN) if blocked.
 *   3. Otherwise forwards upstream -- via DNS-over-TLS to the configured
 *      profile's resolver when the profile has a hostname and dns_use_dot is
 *      set (RFC 7858, length-prefixed, real certificate-chain + hostname
 *      verification via esp_crt_bundle_attach, independent of this repo's
 *      global CONFIG_ESP_TLS_INSECURE Kconfig default), or plain UDP:53
 *      otherwise.
 *
 * This is pure DNS proxying/filtering -- it never touches HTTP(S) traffic,
 * never serves a portal page, and never inspects/alters anything beyond the
 * DNS query/answer. Not a MITM tool. */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "wifi_filter_config.h"
#include "wifi_filter.h" // WifiFilterDnsLogEntry

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the proxy task. Safe to call once; wifi_filter_dns_set_config()
 * updates the live profile/use_dot without a restart. */
bool wifi_filter_dns_start(const WifiFilterConfig* cfg);

/* Updates the profile/use_dot used for the NEXT query onward. Does not
 * affect an in-flight forward. */
void wifi_filter_dns_set_config(const WifiFilterConfig* cfg);

void wifi_filter_dns_stop(void);

/* Recent query log, newest first. Returns number written into out. */
uint16_t wifi_filter_dns_get_recent(WifiFilterDnsLogEntry* out, uint16_t max_out);

void wifi_filter_dns_get_counters(uint32_t* out_queries_total, uint32_t* out_blocked_total);
void wifi_filter_dns_reset_counters(void);

#ifdef __cplusplus
}
#endif
