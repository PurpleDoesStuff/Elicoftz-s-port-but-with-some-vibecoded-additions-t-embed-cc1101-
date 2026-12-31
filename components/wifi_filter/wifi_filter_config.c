#include "wifi_filter_config.h"

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/stream/file_stream.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define TAG "WifiFilterCfg"

#define WIFI_FILTER_DIR         "/ext/wifi"
#define WIFI_FILTER_CONFIG_PATH "/ext/wifi/wifi_filter_config.txt"

void wifi_filter_config_set_defaults(WifiFilterConfig* out) {
    memset(out, 0, sizeof(WifiFilterConfig));
    strncpy(out->hotspot_ssid, "T-Embed Filter", WIFI_FILTER_SSID_MAX);
    out->hotspot_password[0] = '\0'; // open by default; user is nudged to set one in-app
    out->hotspot_hidden = false;
    out->hotspot_channel = 0; // auto
    out->max_clients = 4;
    out->gateway_ip = 0xC0A80401u; // 192.168.4.1 (host order)
    strncpy(out->dns_profile, "AdGuard_Default", WIFI_FILTER_DNS_PROFILE_NAME_MAX);
    out->dns_use_dot = true;
    out->sta_mac_mode = WifiFilterMacDefault;
    out->auto_start = false;
    out->auto_reconnect = true;
    out->whitelist_mode = false;
    out->ap_client_isolation = true; // safer default for an open/shared hotspot
    out->watchdog_enabled = true;
    out->auto_kill_switch = false;
    out->captive_portal_manual = false;
}

static void trim_copy(char* out, size_t out_len, const char* in) {
    size_t n = strlen(in);
    while(n > 0 && (in[n - 1] == '\n' || in[n - 1] == '\r' || in[n - 1] == ' ')) n--;
    if(n >= out_len) n = out_len - 1;
    memcpy(out, in, n);
    out[n] = '\0';
}

void wifi_filter_config_load(WifiFilterConfig* out) {
    furi_assert(out);
    wifi_filter_config_set_defaults(out);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* s = file_stream_alloc(storage);
    bool any = false;

    if(file_stream_open(s, WIFI_FILTER_CONFIG_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        any = true;
        FuriString* line = furi_string_alloc();
        while(stream_read_line(s, line)) {
            furi_string_trim(line);
            const char* c = furi_string_get_cstr(line);
            if(c[0] == '#' || c[0] == '\0') continue;

            if(strncmp(c, "upstream_ssid=", 14) == 0) {
                trim_copy(out->upstream_ssid, sizeof(out->upstream_ssid), c + 14);
            } else if(strncmp(c, "hotspot_ssid=", 13) == 0) {
                trim_copy(out->hotspot_ssid, sizeof(out->hotspot_ssid), c + 13);
            } else if(strncmp(c, "hotspot_password=", 18) == 0) {
                trim_copy(out->hotspot_password, sizeof(out->hotspot_password), c + 18);
            } else if(strncmp(c, "hotspot_hidden=", 15) == 0) {
                out->hotspot_hidden = atoi(c + 15) != 0;
            } else if(strncmp(c, "hotspot_channel=", 16) == 0) {
                out->hotspot_channel = (uint8_t)atoi(c + 16);
            } else if(strncmp(c, "max_clients=", 12) == 0) {
                int v = atoi(c + 12);
                if(v < 1) v = 1;
                if(v > 8) v = 8;
                out->max_clients = (uint8_t)v;
            } else if(strncmp(c, "gateway_ip=", 11) == 0) {
                unsigned a, b, cc, d;
                if(sscanf(c + 11, "%u.%u.%u.%u", &a, &b, &cc, &d) == 4) {
                    out->gateway_ip = ((a & 0xff) << 24) | ((b & 0xff) << 16) |
                                       ((cc & 0xff) << 8) | (d & 0xff);
                }
            } else if(strncmp(c, "dns_profile=", 12) == 0) {
                trim_copy(out->dns_profile, sizeof(out->dns_profile), c + 12);
            } else if(strncmp(c, "dns_use_dot=", 12) == 0) {
                out->dns_use_dot = atoi(c + 12) != 0;
            } else if(strncmp(c, "sta_mac_mode=", 13) == 0) {
                int v = atoi(c + 13);
                if(v >= 0 && v <= 2) out->sta_mac_mode = (WifiFilterMacMode)v;
            } else if(strncmp(c, "sta_mac_custom=", 15) == 0) {
                unsigned m[6];
                if(sscanf(
                       c + 15,
                       "%x:%x:%x:%x:%x:%x",
                       &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
                    for(int i = 0; i < 6; i++) out->sta_mac_custom[i] = (uint8_t)m[i];
                }
            } else if(strncmp(c, "auto_start=", 11) == 0) {
                out->auto_start = atoi(c + 11) != 0;
            } else if(strncmp(c, "auto_reconnect=", 15) == 0) {
                out->auto_reconnect = atoi(c + 15) != 0;
            } else if(strncmp(c, "whitelist_mode=", 15) == 0) {
                out->whitelist_mode = atoi(c + 15) != 0;
            } else if(strncmp(c, "ap_client_isolation=", 20) == 0) {
                out->ap_client_isolation = atoi(c + 20) != 0;
            } else if(strncmp(c, "watchdog_enabled=", 17) == 0) {
                out->watchdog_enabled = atoi(c + 17) != 0;
            } else if(strncmp(c, "auto_kill_switch=", 17) == 0) {
                out->auto_kill_switch = atoi(c + 17) != 0;
            } else if(strncmp(c, "captive_portal_manual=", 22) == 0) {
                out->captive_portal_manual = atoi(c + 22) != 0;
            }
        }
        furi_string_free(line);
    }
    stream_free(s);
    furi_record_close(RECORD_STORAGE);

    if(!any) {
        FURI_LOG_I(TAG, "no config file yet, writing defaults");
        wifi_filter_config_save(out);
    }
}

bool wifi_filter_config_save(const WifiFilterConfig* cfg) {
    furi_assert(cfg);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, WIFI_FILTER_DIR);
    Stream* s = file_stream_alloc(storage);
    bool ok = false;

    if(file_stream_open(s, WIFI_FILTER_CONFIG_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        stream_write_format(s, "# Wi-Fi Filter config -- edit here or in the app.\n");
        stream_write_format(s, "upstream_ssid=%s\n", cfg->upstream_ssid);
        stream_write_format(s, "hotspot_ssid=%s\n", cfg->hotspot_ssid);
        stream_write_format(s, "hotspot_password=%s\n", cfg->hotspot_password);
        stream_write_format(s, "hotspot_hidden=%d\n", cfg->hotspot_hidden ? 1 : 0);
        stream_write_format(s, "hotspot_channel=%u\n", cfg->hotspot_channel);
        stream_write_format(s, "max_clients=%u\n", cfg->max_clients);
        stream_write_format(
            s,
            "gateway_ip=%u.%u.%u.%u\n",
            (unsigned)((cfg->gateway_ip >> 24) & 0xff),
            (unsigned)((cfg->gateway_ip >> 16) & 0xff),
            (unsigned)((cfg->gateway_ip >> 8) & 0xff),
            (unsigned)(cfg->gateway_ip & 0xff));
        stream_write_format(s, "dns_profile=%s\n", cfg->dns_profile);
        stream_write_format(s, "dns_use_dot=%d\n", cfg->dns_use_dot ? 1 : 0);
        stream_write_format(s, "sta_mac_mode=%d\n", (int)cfg->sta_mac_mode);
        stream_write_format(
            s,
            "sta_mac_custom=%02x:%02x:%02x:%02x:%02x:%02x\n",
            cfg->sta_mac_custom[0],
            cfg->sta_mac_custom[1],
            cfg->sta_mac_custom[2],
            cfg->sta_mac_custom[3],
            cfg->sta_mac_custom[4],
            cfg->sta_mac_custom[5]);
        stream_write_format(s, "auto_start=%d\n", cfg->auto_start ? 1 : 0);
        stream_write_format(s, "auto_reconnect=%d\n", cfg->auto_reconnect ? 1 : 0);
        stream_write_format(s, "whitelist_mode=%d\n", cfg->whitelist_mode ? 1 : 0);
        stream_write_format(s, "ap_client_isolation=%d\n", cfg->ap_client_isolation ? 1 : 0);
        stream_write_format(s, "watchdog_enabled=%d\n", cfg->watchdog_enabled ? 1 : 0);
        stream_write_format(s, "auto_kill_switch=%d\n", cfg->auto_kill_switch ? 1 : 0);
        stream_write_format(
            s, "captive_portal_manual=%d\n", cfg->captive_portal_manual ? 1 : 0);
        ok = true;
    } else {
        FURI_LOG_E(TAG, "failed to open %s for write", WIFI_FILTER_CONFIG_PATH);
    }

    stream_free(s);
    furi_record_close(RECORD_STORAGE);
    return ok;
}
