#include "wifi_filter_dns_profiles.h"

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/stream/file_stream.h>
#include <string.h>
#include <stdio.h>

#define TAG "WifiFilterDns"
#define DNS_DIR "/ext/DNS"

typedef struct {
    const char* filename; // without directory, with .txt
    const char* name; // without .txt
    const char* primary;
    const char* secondary;
    const char* hostname; // DoT SNI/cert CN
} BuiltinProfile;

// Default active profile per the spec: AdGuard_Default.
static const BuiltinProfile s_builtins[] = {
    {"AdGuard_Default.txt", "AdGuard_Default", "94.140.14.14", "94.140.15.15", "dns.adguard.com"},
    {"AdGuard_Family.txt", "AdGuard_Family", "94.140.14.15", "94.140.15.16", "dns-family.adguard.com"},
    {"Cloudflare.txt", "Cloudflare", "1.1.1.1", "1.0.0.1", "cloudflare-dns.com"},
    {"Quad9.txt", "Quad9", "9.9.9.9", "149.112.112.112", "dns.quad9.net"},
};

static void write_profile_file(Storage* storage, const BuiltinProfile* p) {
    char path[64];
    snprintf(path, sizeof(path), "%s/%s", DNS_DIR, p->filename);

    if(storage_common_stat(storage, path, NULL) == FSE_OK) return; // don't clobber user edits

    Stream* s = file_stream_alloc(storage);
    if(file_stream_open(s, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        stream_write_format(s, "primary=%s\n", p->primary);
        if(p->secondary && p->secondary[0]) stream_write_format(s, "secondary=%s\n", p->secondary);
        if(p->hostname && p->hostname[0]) stream_write_format(s, "hostname=%s\n", p->hostname);
    } else {
        FURI_LOG_W(TAG, "could not create default profile %s", path);
    }
    stream_free(s);
}

void wifi_filter_dns_profiles_ensure_defaults(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, DNS_DIR);
    for(size_t i = 0; i < sizeof(s_builtins) / sizeof(s_builtins[0]); i++) {
        write_profile_file(storage, &s_builtins[i]);
    }
    furi_record_close(RECORD_STORAGE);
}

static bool parse_ip(const char* s, uint32_t* out_host_order) {
    unsigned a, b, c, d;
    if(sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return false;
    if(a > 255 || b > 255 || c > 255 || d > 255) return false;
    *out_host_order = (a << 24) | (b << 16) | (c << 8) | d;
    return true;
}

static void trim_copy(char* out, size_t out_len, const char* in) {
    size_t n = strlen(in);
    while(n > 0 && (in[n - 1] == '\n' || in[n - 1] == '\r' || in[n - 1] == ' ')) n--;
    if(n >= out_len) n = out_len - 1;
    memcpy(out, in, n);
    out[n] = '\0';
}

bool wifi_filter_dns_profile_load(const char* name, WifiFilterDnsProfile* out) {
    if(!name || !name[0] || !out) return false;
    memset(out, 0, sizeof(*out));
    trim_copy(out->name, sizeof(out->name), name);

    if(strcmp(name, "Upstream DHCP DNS") == 0) {
        out->primary_ip = 0;
        return true; // virtual profile, no file
    }

    char path[64];
    snprintf(path, sizeof(path), "%s/%s.txt", DNS_DIR, name);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* s = file_stream_alloc(storage);
    bool ok = false;

    if(file_stream_open(s, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        ok = true;
        FuriString* line = furi_string_alloc();
        while(stream_read_line(s, line)) {
            furi_string_trim(line);
            const char* c = furi_string_get_cstr(line);
            if(strncmp(c, "primary=", 8) == 0) {
                parse_ip(c + 8, &out->primary_ip);
            } else if(strncmp(c, "secondary=", 10) == 0) {
                parse_ip(c + 10, &out->secondary_ip);
            } else if(strncmp(c, "hostname=", 9) == 0) {
                trim_copy(out->hostname, sizeof(out->hostname), c + 9);
            }
        }
        furi_string_free(line);
    }
    stream_free(s);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

bool wifi_filter_dns_profile_save(const WifiFilterDnsProfile* profile) {
    if(!profile || !profile->name[0]) return false;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, DNS_DIR);

    char path[64];
    snprintf(path, sizeof(path), "%s/%s.txt", DNS_DIR, profile->name);

    Stream* s = file_stream_alloc(storage);
    bool ok = false;
    if(file_stream_open(s, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        stream_write_format(
            s,
            "primary=%u.%u.%u.%u\n",
            (unsigned)((profile->primary_ip >> 24) & 0xff),
            (unsigned)((profile->primary_ip >> 16) & 0xff),
            (unsigned)((profile->primary_ip >> 8) & 0xff),
            (unsigned)(profile->primary_ip & 0xff));
        if(profile->secondary_ip) {
            stream_write_format(
                s,
                "secondary=%u.%u.%u.%u\n",
                (unsigned)((profile->secondary_ip >> 24) & 0xff),
                (unsigned)((profile->secondary_ip >> 16) & 0xff),
                (unsigned)((profile->secondary_ip >> 8) & 0xff),
                (unsigned)(profile->secondary_ip & 0xff));
        }
        if(profile->hostname[0]) stream_write_format(s, "hostname=%s\n", profile->hostname);
        ok = true;
    }
    stream_free(s);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

uint16_t wifi_filter_dns_profiles_list(WifiFilterDnsProfile* out, uint16_t max_out) {
    if(!out || max_out == 0) return 0;
    uint16_t count = 0;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* dir = storage_file_alloc(storage);

    if(storage_dir_open(dir, DNS_DIR)) {
        char name[64];
        FileInfo info;
        while(count < max_out && storage_dir_read(dir, &info, name, sizeof(name))) {
            if(info.flags & FSF_DIRECTORY) continue;
            size_t len = strlen(name);
            if(len < 5 || strcmp(name + len - 4, ".txt") != 0) continue;

            char stem[WIFI_FILTER_DNS_NAME_MAX + 1];
            size_t stem_len = len - 4;
            if(stem_len > WIFI_FILTER_DNS_NAME_MAX) stem_len = WIFI_FILTER_DNS_NAME_MAX;
            memcpy(stem, name, stem_len);
            stem[stem_len] = '\0';

            if(wifi_filter_dns_profile_load(stem, &out[count])) {
                count++;
            }
        }
    } else {
        FURI_LOG_W(TAG, "could not open %s for listing", DNS_DIR);
    }

    storage_dir_close(dir);
    storage_file_free(dir);
    furi_record_close(RECORD_STORAGE);
    return count;
}
