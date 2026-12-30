#include "wifi_filter_blocklist.h"

#include <furi.h>
#include <storage/storage.h>
#include <toolbox/stream/file_stream.h>
#include <esp_heap_caps.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

#define TAG "WifiFilterBlock"
#define ADBLOCK_HOSTS_PATH "/ext/wifi/adblock_hosts.txt"
#define ADBLOCK_DIR        "/ext/wifi"

// A handful of well-known ad/tracker domains, blocked with their subdomains.
// Deliberately conservative (ads/analytics/tracking only, nothing that tends
// to break page functionality) -- the SD card list is where a user grows it.
static const char* const s_builtin_wildcard[] = {
    "doubleclick.net",
    "googlesyndication.com",
    "googleadservices.com",
    "google-analytics.com",
    "adservice.google.com",
    "adnxs.com",
    "scorecardresearch.com",
    "quantserve.com",
    "outbrain.com",
    "taboola.com",
    "criteo.com",
    "moatads.com",
    "adsrvr.org",
    "rlcdn.com",
    "mopub.com",
    "amazon-adsystem.com",
    "ads.yahoo.com",
    "advertising.com",
    "pubmatic.com",
    "openx.net",
    "casalemedia.com",
    "bluekai.com",
    "exelator.com",
    "adform.net",
    "yieldmo.com",
    "appsflyer.com",
    "branch.io",
    "flurry.com",
    "mixpanel.com",
    "segment.io",
};

typedef struct {
    uint64_t* exact; // sorted
    size_t exact_count;
    uint64_t* wildcard; // sorted, matches domain itself + any subdomain
    size_t wildcard_count;
} BlocklistTables;

static BlocklistTables s_tables = {0};
static bool s_inited = false;

static uint64_t fnv1a_lower(const char* s) {
    uint64_t h = 1469598103934665603ULL;
    for(; *s; s++) {
        char c = (char)tolower((unsigned char)*s);
        h ^= (uint8_t)c;
        h *= 1099511628211ULL;
    }
    return h;
}

static int cmp_u64(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return (x > y) - (x < y);
}

static bool bsearch_u64(const uint64_t* arr, size_t n, uint64_t key) {
    if(!arr || n == 0) return false;
    return bsearch(&key, arr, n, sizeof(uint64_t), cmp_u64) != NULL;
}

// Parsed domain lists collected during a reload, before hashing/sorting.
typedef struct {
    char** items;
    size_t count;
    size_t cap;
} StrList;

static void strlist_push(StrList* l, const char* s) {
    if(l->count == l->cap) {
        size_t new_cap = l->cap ? l->cap * 2 : 64;
        char** grown = realloc(l->items, new_cap * sizeof(char*));
        if(!grown) return;
        l->items = grown;
        l->cap = new_cap;
    }
    l->items[l->count] = strdup(s);
    if(l->items[l->count]) l->count++;
}

static void strlist_free(StrList* l) {
    for(size_t i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static void normalize_domain(char* d) {
    for(char* p = d; *p; p++) *p = (char)tolower((unsigned char)*p);
    size_t n = strlen(d);
    while(n > 0 && (d[n - 1] == '\r' || d[n - 1] == '\n' || d[n - 1] == ' ' || d[n - 1] == '.')) {
        d[--n] = '\0';
    }
}

// Parses one line of adblock_hosts.txt into (domain, is_wildcard). Supports:
//   0.0.0.0 example.com   /  127.0.0.1 example.com   (hosts format)
//   example.com                                       (bare domain, exact)
//   *.example.com                                      (wildcard incl. subdomains)
// Comments ('#') and blank lines are skipped. IPv6 host lines (::1 ...) are
// skipped -- irrelevant for our purposes.
static bool parse_hosts_line(const char* raw, char* domain_out, size_t out_size, bool* wildcard) {
    char line[256];
    strncpy(line, raw, sizeof(line) - 1);
    line[sizeof(line) - 1] = '\0';

    char* p = line;
    while(*p == ' ' || *p == '\t') p++;
    if(*p == '\0' || *p == '#') return false;

    char* tok = strtok(p, " \t");
    if(!tok) return false;

    char* domain_tok = tok;
    if(strcmp(tok, "0.0.0.0") == 0 || strcmp(tok, "127.0.0.1") == 0) {
        char* next = strtok(NULL, " \t");
        if(!next) return false;
        domain_tok = next;
    } else if(strchr(tok, ':') != NULL) {
        return false; // IPv6 host line, not supported
    }

    *wildcard = false;
    if(strncmp(domain_tok, "*.", 2) == 0) {
        *wildcard = true;
        domain_tok += 2;
    }
    if(domain_tok[0] == '\0') return false;

    strncpy(domain_out, domain_tok, out_size - 1);
    domain_out[out_size - 1] = '\0';
    normalize_domain(domain_out);
    return domain_out[0] != '\0';
}

static void free_tables(void) {
    if(s_tables.exact) heap_caps_free(s_tables.exact);
    if(s_tables.wildcard) heap_caps_free(s_tables.wildcard);
    memset(&s_tables, 0, sizeof(s_tables));
}

void wifi_filter_blocklist_init(void) {
    if(s_inited) return;
    s_inited = true;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, ADBLOCK_DIR);
    furi_record_close(RECORD_STORAGE);
    wifi_filter_blocklist_reload();
}

void wifi_filter_blocklist_reload(void) {
    StrList exact_list = {0};
    StrList wildcard_list = {0};

    // Built-ins are all wildcard (block the domain + subdomains).
    for(size_t i = 0; i < sizeof(s_builtin_wildcard) / sizeof(s_builtin_wildcard[0]); i++) {
        strlist_push(&wildcard_list, s_builtin_wildcard[i]);
    }

    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* s = file_stream_alloc(storage);
    if(file_stream_open(s, ADBLOCK_HOSTS_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        FuriString* line = furi_string_alloc();
        while(stream_read_line(s, line)) {
            char domain[256];
            bool wildcard = false;
            if(parse_hosts_line(furi_string_get_cstr(line), domain, sizeof(domain), &wildcard)) {
                strlist_push(wildcard ? &wildcard_list : &exact_list, domain);
            }
        }
        furi_string_free(line);
    }
    stream_free(s);
    furi_record_close(RECORD_STORAGE);

    uint64_t* exact_hashes = NULL;
    uint64_t* wildcard_hashes = NULL;
    if(exact_list.count) {
        exact_hashes = heap_caps_malloc(exact_list.count * sizeof(uint64_t), MALLOC_CAP_SPIRAM);
    }
    if(wildcard_list.count) {
        wildcard_hashes =
            heap_caps_malloc(wildcard_list.count * sizeof(uint64_t), MALLOC_CAP_SPIRAM);
    }

    size_t exact_n = 0, wildcard_n = 0;
    if(exact_hashes) {
        for(size_t i = 0; i < exact_list.count; i++) {
            exact_hashes[exact_n++] = fnv1a_lower(exact_list.items[i]);
        }
        qsort(exact_hashes, exact_n, sizeof(uint64_t), cmp_u64);
    }
    if(wildcard_hashes) {
        for(size_t i = 0; i < wildcard_list.count; i++) {
            wildcard_hashes[wildcard_n++] = fnv1a_lower(wildcard_list.items[i]);
        }
        qsort(wildcard_hashes, wildcard_n, sizeof(uint64_t), cmp_u64);
    }

    strlist_free(&exact_list);
    strlist_free(&wildcard_list);

    free_tables();
    s_tables.exact = exact_hashes;
    s_tables.exact_count = exact_n;
    s_tables.wildcard = wildcard_hashes;
    s_tables.wildcard_count = wildcard_n;

    FURI_LOG_I(
        TAG,
        "blocklist reloaded: %u exact, %u wildcard roots",
        (unsigned)exact_n,
        (unsigned)wildcard_n);
}

bool wifi_filter_blocklist_is_blocked(const char* domain) {
    if(!domain || !domain[0]) return false;
    char buf[256];
    strncpy(buf, domain, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    normalize_domain(buf);

    if(bsearch_u64(s_tables.exact, s_tables.exact_count, fnv1a_lower(buf))) return true;

    // Check the full name and every parent suffix against the wildcard set:
    // "a.b.ads.example.com" -> "a.b.ads.example.com", "b.ads.example.com",
    // "ads.example.com", "example.com", "com".
    char* cursor = buf;
    while(cursor) {
        if(bsearch_u64(s_tables.wildcard, s_tables.wildcard_count, fnv1a_lower(cursor))) {
            return true;
        }
        char* dot = strchr(cursor, '.');
        cursor = dot ? dot + 1 : NULL;
    }
    return false;
}

uint32_t wifi_filter_blocklist_domain_count(void) {
    return (uint32_t)(s_tables.exact_count + s_tables.wildcard_count);
}

bool wifi_filter_blocklist_add_domain(const char* domain) {
    if(!domain || !domain[0]) return false;
    char buf[256];
    strncpy(buf, domain, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    normalize_domain(buf);
    if(buf[0] == '\0') return false;

    if(wifi_filter_blocklist_is_blocked(buf)) return true; // already covered

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, ADBLOCK_DIR);
    Stream* s = file_stream_alloc(storage);
    bool ok = false;
    if(file_stream_open(s, ADBLOCK_HOSTS_PATH, FSAM_READ_WRITE, FSOM_OPEN_ALWAYS)) {
        stream_seek(s, 0, StreamOffsetFromEnd);
        stream_write_format(s, "*.%s\n", buf);
        ok = true;
    }
    stream_free(s);
    furi_record_close(RECORD_STORAGE);

    if(ok) wifi_filter_blocklist_reload();
    return ok;
}

bool wifi_filter_blocklist_remove_domain(const char* domain) {
    if(!domain || !domain[0]) return false;
    char target[256];
    strncpy(target, domain, sizeof(target) - 1);
    target[sizeof(target) - 1] = '\0';
    normalize_domain(target);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* in = file_stream_alloc(storage);
    bool have_file = file_stream_open(in, ADBLOCK_HOSTS_PATH, FSAM_READ, FSOM_OPEN_EXISTING);
    if(!have_file) {
        stream_free(in);
        furi_record_close(RECORD_STORAGE);
        return true; // nothing to remove
    }

    FuriString* kept = furi_string_alloc();
    FuriString* line = furi_string_alloc();
    while(stream_read_line(in, line)) {
        char domain_buf[256];
        bool wildcard = false;
        bool parsed =
            parse_hosts_line(furi_string_get_cstr(line), domain_buf, sizeof(domain_buf), &wildcard);
        bool drop = parsed && strcmp(domain_buf, target) == 0;
        if(!drop) {
            furi_string_cat(kept, line);
            furi_string_cat_str(kept, "\n");
        }
    }
    furi_string_free(line);
    stream_free(in);

    Stream* out = file_stream_alloc(storage);
    bool ok = false;
    if(file_stream_open(out, ADBLOCK_HOSTS_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        stream_write_string(out, kept);
        ok = true;
    }
    stream_free(out);
    furi_string_free(kept);
    furi_record_close(RECORD_STORAGE);

    if(ok) wifi_filter_blocklist_reload();
    return ok;
}
