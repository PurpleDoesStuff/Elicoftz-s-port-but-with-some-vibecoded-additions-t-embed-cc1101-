#include "wifi_filter_dns.h"
#include "wifi_filter_bridge.h"
#include "wifi_filter_blocklist.h"
#include "wifi_filter_dns_profiles.h"

#include <esp_tls.h>
#include <esp_crt_bundle.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <lwip/inet.h>
#include <furi.h>

#include <string.h>
#include <stdio.h>

#define TAG "WifiFilterDns"

#define DNS_PORT 53
#define DOT_PORT 853
#define DNS_BUF_SIZE 512
#define DNS_TASK_STACK 6144
#define FORWARD_TIMEOUT_SEC 3
#define DOT_CONNECT_TIMEOUT_MS 3000
#define DNS_LOG_CAPACITY 32

static bool s_running = false;
static volatile bool s_stop = false;
static int s_sock = -1;
static FuriThread* s_thread = NULL;

static FuriMutex* s_cfg_mutex = NULL;
static WifiFilterDnsProfile s_profile;
static bool s_use_dot = false;

static FuriMutex* s_stats_mutex = NULL;
static uint32_t s_queries_total = 0;
static uint32_t s_blocked_total = 0;

typedef struct {
    char domain[80];
    bool blocked;
} DnsLogSlot;
static DnsLogSlot s_log[DNS_LOG_CAPACITY];
static size_t s_log_head = 0;
static size_t s_log_count = 0;

static esp_tls_t* s_dot_conn = NULL;

// ---------------------------------------------------------------------------

static void load_profile_locked(const WifiFilterConfig* cfg) {
    WifiFilterDnsProfile profile = {0};
    if(!wifi_filter_dns_profile_load(cfg->dns_profile, &profile)) {
        // Unknown/missing profile name: fall back to the virtual "Upstream
        // DHCP DNS" pseudo-profile (primary_ip=0) rather than going dark.
        strncpy(profile.name, "Upstream DHCP DNS", sizeof(profile.name) - 1);
    }
    furi_mutex_acquire(s_cfg_mutex, FuriWaitForever);
    s_profile = profile;
    s_use_dot = cfg->dns_use_dot && profile.hostname[0] != '\0';
    furi_mutex_release(s_cfg_mutex);
}

static void log_query(const char* domain, bool blocked) {
    furi_mutex_acquire(s_stats_mutex, FuriWaitForever);
    s_queries_total++;
    if(blocked) s_blocked_total++;
    DnsLogSlot* slot = &s_log[s_log_head];
    strncpy(slot->domain, domain, sizeof(slot->domain) - 1);
    slot->domain[sizeof(slot->domain) - 1] = '\0';
    slot->blocked = blocked;
    s_log_head = (s_log_head + 1) % DNS_LOG_CAPACITY;
    if(s_log_count < DNS_LOG_CAPACITY) s_log_count++;
    furi_mutex_release(s_stats_mutex);
}

// ---------------------------------------------------------------------------
// Minimal DNS question parsing, lifted from wlan_evil_portal.c's dns_task
// (QNAME-walk only; no compression pointers expected in a question section).

static bool parse_query(
    const uint8_t* buf, int n, char* domain, size_t domain_cap, int* out_qend,
    uint16_t* out_qtype, bool* out_is_a) {
    if(n < 12) return false;
    if((buf[2] & 0xF8) != 0x00) return false; // only standard queries (OPCODE=0, QR=0)

    int p = 12;
    size_t dlen = 0;
    while(p < n && buf[p] != 0) {
        uint8_t lbl = buf[p];
        if(lbl >= 0xC0) return false; // compressed name not expected in a question
        if(p + 1 + lbl > n) return false;
        if(dlen) {
            if(dlen < domain_cap - 1) domain[dlen++] = '.';
        }
        for(int i = 0; i < lbl && dlen < domain_cap - 1; i++) {
            domain[dlen++] = (char)buf[p + 1 + i];
        }
        p += lbl + 1;
    }
    domain[dlen] = 0;
    if(p >= n || buf[p] != 0) return false;
    if(p + 5 > n) return false; // need null + QType + QClass

    uint16_t qtype = (uint16_t)((buf[p + 1] << 8) | buf[p + 2]);
    *out_qend = p + 1 + 4;
    *out_qtype = qtype;
    *out_is_a = (qtype == 1 || qtype == 255);
    return true;
}

// Rewrites buf in place into an NXDOMAIN response covering just the original
// question (ad/tracker sinkhole -- no answer records at all, unlike Evil
// Portal's hijack-to-our-IP, so a blocked domain fails closed instead of
// silently pointing at us).
static int build_nxdomain(uint8_t* buf, int qend) {
    buf[2] |= 0x80; // QR = response
    buf[3] = (uint8_t)((buf[3] & 0xF0) | 0x03); // RCODE = NXDOMAIN (low nibble of byte 3)
    buf[6] = 0;
    buf[7] = 0; // ANCount = 0
    buf[8] = 0;
    buf[9] = 0; // NSCount
    buf[10] = 0;
    buf[11] = 0; // ARCount
    return qend;
}

// ---------------------------------------------------------------------------
// Plain UDP:53 forward. Binds the forward socket to the STA interface's IP
// so lwIP picks it as the source in APSTA mode -- without this the upstream
// router sees a packet "from" our AP subnet and silently drops it (same
// pitfall documented in wlan_evil_portal.c's dns_task).

static bool forward_udp(
    const uint8_t* query, int qlen, uint32_t dest_ip_be, uint8_t* out, int out_cap,
    int* out_len) {
    if(dest_ip_be == 0) return false;

    int fwd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if(fwd < 0) return false;

    struct timeval tv = {.tv_sec = FORWARD_TIMEOUT_SEC, .tv_usec = 0};
    setsockopt(fwd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fwd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    uint32_t sta_ip_be = wifi_filter_bridge_get_sta_ip_be();
    if(sta_ip_be != 0) {
        struct sockaddr_in bind_addr = {0};
        bind_addr.sin_family = AF_INET;
        bind_addr.sin_addr.s_addr = sta_ip_be;
        bind(fwd, (struct sockaddr*)&bind_addr, sizeof(bind_addr)); // best-effort
    }

    struct sockaddr_in dst = {0};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(DNS_PORT);
    dst.sin_addr.s_addr = dest_ip_be;

    bool ok = false;
    if(connect(fwd, (struct sockaddr*)&dst, sizeof(dst)) == 0) {
        if(send(fwd, query, qlen, 0) == qlen) {
            int rn = recv(fwd, out, out_cap, 0);
            if(rn > 12) {
                *out_len = rn;
                ok = true;
            }
        }
    }
    close(fwd);
    return ok;
}

// ---------------------------------------------------------------------------
// DNS-over-TLS (RFC 7858): 2-byte big-endian length prefix, otherwise a
// plain DNS message. Dials the profile's resolver by IP (so resolving the
// DoT server itself doesn't need a working DNS path first) but forces SNI +
// certificate hostname/SAN verification against the profile's real hostname
// via esp_tls_cfg_t.common_name, with a real CA chain via
// esp_crt_bundle_attach -- independent of this repo's global
// CONFIG_ESP_TLS_INSECURE / CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY Kconfig
// defaults, which only apply when a caller leaves verification unset.

static esp_tls_t* dot_connect(const WifiFilterDnsProfile* profile, uint32_t ip_be_host_order) {
    char ip_str[16];
    snprintf(
        ip_str, sizeof(ip_str), "%u.%u.%u.%u", (unsigned)((ip_be_host_order >> 24) & 0xff),
        (unsigned)((ip_be_host_order >> 16) & 0xff), (unsigned)((ip_be_host_order >> 8) & 0xff),
        (unsigned)(ip_be_host_order & 0xff));

    esp_tls_cfg_t cfg = {0};
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.common_name = profile->hostname;
    cfg.timeout_ms = DOT_CONNECT_TIMEOUT_MS;
    cfg.non_block = false;

    esp_tls_t* tls = esp_tls_init();
    if(!tls) return NULL;
    if(esp_tls_conn_new_sync(ip_str, (int)strlen(ip_str), DOT_PORT, &cfg, tls) != 1) {
        ESP_LOGW(TAG, "DoT TLS connect to %s (%s) failed", ip_str, profile->hostname);
        esp_tls_conn_destroy(tls);
        return NULL;
    }
    return tls;
}

static bool dot_exchange(esp_tls_t* tls, const uint8_t* query, int qlen, uint8_t* out, int out_cap, int* out_len) {
    uint8_t hdr[2] = {(uint8_t)((qlen >> 8) & 0xFF), (uint8_t)(qlen & 0xFF)};
    int w = esp_tls_conn_write(tls, hdr, 2);
    if(w != 2) return false;

    int written = 0;
    while(written < qlen) {
        w = esp_tls_conn_write(tls, query + written, qlen - written);
        if(w <= 0) return false;
        written += w;
    }

    uint8_t rhdr[2];
    int got = 0;
    while(got < 2) {
        int r = esp_tls_conn_read(tls, rhdr + got, 2 - got);
        if(r <= 0) return false;
        got += r;
    }
    int rlen = (rhdr[0] << 8) | rhdr[1];
    if(rlen <= 0 || rlen > out_cap) return false;

    int total = 0;
    while(total < rlen) {
        int r = esp_tls_conn_read(tls, out + total, rlen - total);
        if(r <= 0) return false;
        total += r;
    }
    *out_len = total;
    return true;
}

static bool forward_dot(
    const WifiFilterDnsProfile* profile, const uint8_t* query, int qlen, uint8_t* out,
    int out_cap, int* out_len) {
    if(!profile->hostname[0]) return false;

    uint32_t ips[2] = {profile->primary_ip, profile->secondary_ip};
    for(int i = 0; i < 2; i++) {
        if(ips[i] == 0) continue;

        if(!s_dot_conn) s_dot_conn = dot_connect(profile, ips[i]);
        if(s_dot_conn && dot_exchange(s_dot_conn, query, qlen, out, out_cap, out_len)) return true;

        // Either no connection yet, or a stale/broken one (the resolver may
        // have closed an idle TLS session) -- drop it and try once more
        // fresh before moving on to the next resolver IP.
        if(s_dot_conn) {
            esp_tls_conn_destroy(s_dot_conn);
            s_dot_conn = NULL;
        }
        s_dot_conn = dot_connect(profile, ips[i]);
        if(s_dot_conn && dot_exchange(s_dot_conn, query, qlen, out, out_cap, out_len)) return true;
        if(s_dot_conn) {
            esp_tls_conn_destroy(s_dot_conn);
            s_dot_conn = NULL;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------

static int32_t dns_task_fn(void* ctx) {
    UNUSED(ctx);

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if(sock < 0) {
        ESP_LOGE(TAG, "DNS proxy: socket() failed");
        return -1;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(DNS_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if(bind(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "DNS proxy: bind() failed");
        close(sock);
        return -1;
    }

    struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    s_sock = sock;
    ESP_LOGI(TAG, "DNS filter proxy listening on :53");

    uint8_t buf[DNS_BUF_SIZE];
    uint8_t fwd_buf[DNS_BUF_SIZE];
    char domain[128];

    while(!s_stop) {
        struct sockaddr_in src;
        socklen_t slen = sizeof(src);
        int n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr*)&src, &slen);
        if(n <= 0) continue;

        int qend;
        uint16_t qtype;
        bool is_a;
        if(!parse_query(buf, n, domain, sizeof(domain), &qend, &qtype, &is_a)) continue;

        // Captive-portal helper: pass straight through to the upstream
        // network's own DHCP-handed DNS, unfiltered and unencrypted, so a
        // hotel/airport login page can resolve.
        if(wifi_filter_bridge_get_captive_passthrough()) {
            int rn = 0;
            uint32_t dest = wifi_filter_bridge_get_upstream_dns_be();
            if(dest != 0 && forward_udp(buf, n, dest, fwd_buf, sizeof(fwd_buf), &rn)) {
                sendto(sock, fwd_buf, rn, 0, (struct sockaddr*)&src, slen);
            }
            log_query(domain, false);
            continue;
        }

        if(wifi_filter_blocklist_is_blocked(domain)) {
            int total = build_nxdomain(buf, qend);
            sendto(sock, buf, total, 0, (struct sockaddr*)&src, slen);
            log_query(domain, true);
            ESP_LOGI(TAG, "DNS blocked: %s", domain);
            continue;
        }

        furi_mutex_acquire(s_cfg_mutex, FuriWaitForever);
        WifiFilterDnsProfile profile = s_profile;
        bool use_dot = s_use_dot;
        furi_mutex_release(s_cfg_mutex);

        int rn = 0;
        bool ok = false;
        if(use_dot) {
            ok = forward_dot(&profile, buf, n, fwd_buf, sizeof(fwd_buf), &rn);
            if(!ok) {
                ESP_LOGW(
                    TAG, "DoT forward failed for '%s', falling back to plain UDP this query",
                    domain);
            }
        }
        if(!ok) {
            uint32_t dest =
                profile.primary_ip ? htonl(profile.primary_ip) : wifi_filter_bridge_get_upstream_dns_be();
            ok = forward_udp(buf, n, dest, fwd_buf, sizeof(fwd_buf), &rn);
            if(!ok && profile.secondary_ip) {
                ok = forward_udp(buf, n, htonl(profile.secondary_ip), fwd_buf, sizeof(fwd_buf), &rn);
            }
        }
        if(ok) {
            sendto(sock, fwd_buf, rn, 0, (struct sockaddr*)&src, slen);
        }
        log_query(domain, false);
    }

    if(s_dot_conn) {
        esp_tls_conn_destroy(s_dot_conn);
        s_dot_conn = NULL;
    }
    close(sock);
    s_sock = -1;
    return 0;
}

// ---------------------------------------------------------------------------

bool wifi_filter_dns_start(const WifiFilterConfig* cfg) {
    if(s_running) return true;
    if(!s_cfg_mutex) s_cfg_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    if(!s_stats_mutex) s_stats_mutex = furi_mutex_alloc(FuriMutexTypeNormal);

    load_profile_locked(cfg);

    s_stop = false;
    s_thread = furi_thread_alloc_ex("WifiFilterDns", DNS_TASK_STACK, dns_task_fn, NULL);
    furi_thread_start(s_thread);
    s_running = true;
    return true;
}

void wifi_filter_dns_set_config(const WifiFilterConfig* cfg) {
    if(!s_cfg_mutex) return;
    load_profile_locked(cfg);
}

void wifi_filter_dns_stop(void) {
    if(!s_running) return;
    s_stop = true;
    if(s_thread) {
        furi_thread_join(s_thread);
        furi_thread_free(s_thread);
        s_thread = NULL;
    }
    s_running = false;
}

uint16_t wifi_filter_dns_get_recent(WifiFilterDnsLogEntry* out, uint16_t max_out) {
    if(!s_stats_mutex || !out || max_out == 0) return 0;
    furi_mutex_acquire(s_stats_mutex, FuriWaitForever);
    uint16_t n = (uint16_t)(s_log_count < max_out ? s_log_count : max_out);
    for(uint16_t i = 0; i < n; i++) {
        size_t idx = (s_log_head + DNS_LOG_CAPACITY - 1 - i) % DNS_LOG_CAPACITY;
        strncpy(out[i].domain, s_log[idx].domain, sizeof(out[i].domain) - 1);
        out[i].domain[sizeof(out[i].domain) - 1] = '\0';
        out[i].blocked = s_log[idx].blocked;
    }
    furi_mutex_release(s_stats_mutex);
    return n;
}

void wifi_filter_dns_get_counters(uint32_t* out_queries_total, uint32_t* out_blocked_total) {
    uint32_t q = 0, b = 0;
    if(s_stats_mutex) {
        furi_mutex_acquire(s_stats_mutex, FuriWaitForever);
        q = s_queries_total;
        b = s_blocked_total;
        furi_mutex_release(s_stats_mutex);
    }
    if(out_queries_total) *out_queries_total = q;
    if(out_blocked_total) *out_blocked_total = b;
}

void wifi_filter_dns_reset_counters(void) {
    if(!s_stats_mutex) return;
    furi_mutex_acquire(s_stats_mutex, FuriWaitForever);
    s_queries_total = 0;
    s_blocked_total = 0;
    furi_mutex_release(s_stats_mutex);
}
