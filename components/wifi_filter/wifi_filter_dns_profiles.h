#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* /ext/DNS/<Name>.txt profiles: "primary=<ipv4>" + optional "secondary=<ipv4>"
 * + optional "hostname=<dot-hostname>" (enables DNS-over-TLS for that
 * resolver; a custom profile without one falls back to plain UDP:53). */

#define WIFI_FILTER_DNS_NAME_MAX 31

typedef struct {
    char name[WIFI_FILTER_DNS_NAME_MAX + 1];
    uint32_t primary_ip; // host byte order, 0 = "Upstream DHCP DNS" pseudo-profile
    uint32_t secondary_ip; // 0 if none
    char hostname[64]; // DoT SNI/cert hostname; empty = plain DNS only
} WifiFilterDnsProfile;

/* Creates /ext/DNS/ and the four built-in profile files if missing. Safe to
 * call every boot -- never overwrites a file that already exists, so the
 * user's edits persist. */
void wifi_filter_dns_profiles_ensure_defaults(void);

/* Lists every "<Name>.txt" profile under /ext/DNS/, newest-mtime-independent
 * (just a directory scan), up to max_out. Returns the count found. */
uint16_t wifi_filter_dns_profiles_list(WifiFilterDnsProfile* out, uint16_t max_out);

/* Loads one profile by name (without ".txt"). "Upstream DHCP DNS" is a
 * virtual pseudo-profile (not a file): always available, primary_ip=0
 * signals the caller to use whatever the STA's DHCP handed out. */
bool wifi_filter_dns_profile_load(const char* name, WifiFilterDnsProfile* out);

/* Saves/overwrites /ext/DNS/<name>.txt. */
bool wifi_filter_dns_profile_save(const WifiFilterDnsProfile* profile);

#ifdef __cplusplus
}
#endif
