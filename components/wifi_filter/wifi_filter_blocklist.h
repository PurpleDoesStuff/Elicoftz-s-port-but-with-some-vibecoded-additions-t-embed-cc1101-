#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* PSRAM-backed ad/tracker domain blocklist for the DNS filter. Sorted
 * hash arrays (not a tree/hashmap) so a lookup is a binary search -- fast
 * and simple, and the raw domain strings never need to live in RAM at
 * lookup time. Loads a small built-in starter list plus everything in
 * /ext/wifi/adblock_hosts.txt (standard "0.0.0.0 domain.com" hosts-file
 * syntax, bare "domain.com" lines, and "*.domain.com" wildcard-subdomain
 * lines -- all three block the domain AND its subdomains). */

/* Allocates PSRAM structures and does the first load. Idempotent. */
void wifi_filter_blocklist_init(void);

/* Re-parses the built-in list + /ext/wifi/adblock_hosts.txt from scratch and
 * rebuilds the PSRAM tables. Call after add/remove, or when the user edited
 * the file on the SD card directly. */
void wifi_filter_blocklist_reload(void);

bool wifi_filter_blocklist_is_blocked(const char* domain);

uint32_t wifi_filter_blocklist_domain_count(void);

/* Appends "domain" as a wildcard-blocked line to adblock_hosts.txt and
 * reloads. No-op (returns true) if already blocked. */
bool wifi_filter_blocklist_add_domain(const char* domain);

/* Removes every line in adblock_hosts.txt that blocks "domain" (exact or via
 * a wildcard covering it) and reloads. */
bool wifi_filter_blocklist_remove_domain(const char* domain);

#ifdef __cplusplus
}
#endif
