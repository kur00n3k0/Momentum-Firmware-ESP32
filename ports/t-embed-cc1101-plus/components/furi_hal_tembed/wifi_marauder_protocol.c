/**
 * @file wifi_marauder_protocol.c
 * Command parsing, 802.11 frame builders and the pcap record format of the native backend
 *
 * See wifi_marauder_protocol.h. Host-buildable on purpose: the regression test in
 * tools/tests compiles this file against plain C.
 */
#include "wifi_marauder_protocol.h"

#include <string.h>

/* 802.11 header including the sequence, timestamp, interval, capability and the SSID
 * element header: 24 + 8 + 2 + 2 + 2 */
#define BEACON_HEAD_LEN 38u
/* supported rates element and DS parameter set */
#define BEACON_TAIL_LEN 13u

/* ---- helpers ---- */

static int hex_value(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/** @return the position after whitespace, never NULL */
static const char* skip_space(const char* p) {
    while(p && *p == ' ') p++;
    return p ? p : "";
}

/** True if the token starting at @p p is exactly @p word */
static bool token_is(const char* p, const char* word) {
    const size_t len = strlen(word);
    return strncmp(p, word, len) == 0 && (p[len] == '\0' || p[len] == ' ');
}

/** @return the text after @p flag (with its trailing space), NULL if @p p does not hold it */
static const char* after_flag(const char* p, const char* flag) {
    const size_t len = strlen(flag);
    return (strncmp(p, flag, len) == 0) ? p + len : NULL;
}

/** The value of "-x <n>" within @p args, 0 if absent or not a number in [lo, hi] */
static int flag_int(const char* args, const char* flag, int lo, int hi) {
    const char* found = args ? strstr(args, flag) : NULL;
    if(!found) return 0;
    const char* p = skip_space(found + 2);
    int value = 0;
    bool digits = false;
    while(*p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        digits = true;
        p++;
        if(value > hi) return 0;
    }
    if(!digits || value < lo || value > hi) return 0;
    return value;
}

/** The bytes of "-s <mac>" or "-d <mac>": the value may be glued to the flag or follow it */
static bool flag_mac(const char* args, const char* flag, uint8_t mac[6]) {
    const char* found = args ? strstr(args, flag) : NULL;
    if(!found) return false;
    const char* p = skip_space(found + 2);
    /* Accept "saa:bb:..." as well, the app builds the command without a space */
    return marauder_parse_mac(p, mac);
}

/* ---- public ---- */

bool marauder_parse_mac(const char* text, uint8_t mac[6]) {
    if(!text) return false;
    /* Six groups of two hex digits and five separators, then a separator or the end */
    if(strlen(text) < 17) return false;
    if(text[17] != '\0' && text[17] != ' ') return false;
    for(size_t i = 0; i < 6; i++) {
        const int high = hex_value(text[i * 3]);
        const int low = hex_value(text[i * 3 + 1]);
        if(high < 0 || low < 0) return false;
        if(i < 5 && text[i * 3 + 2] != ':') return false;
        mac[i] = (uint8_t)((high << 4) | low);
    }
    return true;
}

bool marauder_parse_attack(const char* args, MarauderAttack* out) {
    if(!out) return false;
    memset(out, 0, sizeof(*out));

    const char* p = skip_space(args);
    const char* type = after_flag(p, "-t ");
    if(type) p = skip_space(type);

    if(token_is(p, "deauth")) {
        out->type = MarauderAttackDeauth;
    } else if(token_is(p, "rickroll")) {
        out->type = MarauderAttackRickroll;
    } else if(token_is(p, "beacon")) {
        out->type = MarauderAttackBeacon;
    } else if(token_is(p, "probe")) {
        out->type = MarauderAttackProbe;
    } else {
        out->type = MarauderAttackNone;
        return false;
    }

    const char* flags = args ? args : "";
    out->ap_list = strstr(flags, "-a") != NULL;
    out->ssid_list = strstr(flags, "-l") != NULL;
    out->random = strstr(flags, "-r") != NULL;
    /* A negative MAC like "-s bad" still parses as absent */
    out->has_src = flag_mac(flags, "-s", out->src);
    out->has_dst = flag_mac(flags, "-d", out->dst);
    /* Channels 1..13; -c without a number means "the selected AP's channel" */
    out->channel = flag_int(flags, "-c", 1, 13);

    if(out->type == MarauderAttackBeacon && !out->ap_list && !out->ssid_list && !out->random) {
        /* The app always sends one of them; treat a bare command as the SSID list */
        out->ssid_list = true;
    }
    return true;
}

MarauderListKind marauder_list_kind(const char* args) {
    const char* p = skip_space(args);
    /* No arguments at all means the AP list; anything else has to be a "-x" flag */
    if(!*p) return MarauderListAps;
    const char* flag = after_flag(p, "-");
    if(!flag) return MarauderListUnsupported;
    switch(flag[0]) {
    case 'a':
        return MarauderListAps;
    case 's':
        return MarauderListSsids;
    case 'c':
        return MarauderListStations;
    default:
        return MarauderListUnsupported;
    }
}

size_t marauder_parse_indices(const char* args, uint16_t* out, size_t max) {
    if(!args || !out || !max) return 0;
    const char* p = args;
    size_t count = 0;
    while(*p) {
        while(*p == ' ' || *p == ',' || *p == '-') p++;
        if(!*p) break;
        if(*p < '0' || *p > '9') {
            p++;
            continue;
        }
        unsigned value = 0;
        while(*p >= '0' && *p <= '9') {
            value = value * 10 + (unsigned)(*p - '0');
            p++;
            if(value > 0xFFFF) break;
        }
        if(value < max && count < MARAUDER_MAX_INDICES) out[count++] = (uint16_t)value;
    }
    return count;
}

const char* marauder_select_filter(const char* args) {
    const char* found = args ? strstr(args, "-f") : NULL;
    if(!found) return "";
    const char* p = skip_space(found + 2);
    static char filter[64];
    size_t n = 0;
    if(*p == '"') {
        p++;
        while(*p && *p != '"' && n < sizeof(filter) - 1) filter[n++] = *p++;
    } else {
        while(*p && *p != ' ' && n < sizeof(filter) - 1) filter[n++] = *p++;
    }
    filter[n] = '\0';
    return filter;
}

bool marauder_ssid_matches(const char* filter, const uint8_t* ssid, size_t ssid_len) {
    if(!filter || !ssid || !ssid_len) return false;
    const size_t filter_len = strlen(filter);
    if(filter_len == 0 || filter_len > ssid_len) return false;
    if(strcmp(filter, "all") == 0) return false;
    /* Case-sensitive substring over the at most 32 SSID bytes, they are not terminated */
    for(size_t start = 0; start + filter_len <= ssid_len; start++) {
        if(!memcmp(ssid + start, filter, filter_len)) return true;
    }
    return false;
}

int marauder_parse_channel(const char* args) {
    return flag_int(args, "-c", 1, 13);
}

bool marauder_ssid_valid(const char* ssid) {
    if(!ssid) return false;
    const size_t len = strlen(ssid);
    if(len == 0 || len > MARAUDER_SSID_MAX_LEN) return false;
    for(size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)ssid[i];
        if(c < 0x20 || c == 0x7F) return false;
    }
    return true;
}

size_t marauder_build_deauth(
    uint8_t* buf,
    size_t cap,
    const uint8_t* bssid,
    const uint8_t* dst,
    const uint8_t* src) {
    if(!buf || !bssid || cap < 26) return 0;
    uint8_t* f = buf;
    size_t n = 0;
    f[n++] = 0xC0; /* management, deauthentication */
    f[n++] = 0x00;
    f[n++] = 0x00; /* duration */
    f[n++] = 0x00;
    memset(f + n, 0xFF, 6); /* addr1: broadcast unless a station is given */
    n += 6;
    n += 6; /* addr2: source, filled below */
    n += 6; /* addr3: BSSID, filled below */
    f[n++] = 0x00; /* sequence */
    f[n++] = 0x00;
    f[n++] = 0x07; /* reason: class 3 frame from nonassociated STA */
    f[n++] = 0x00;

    if(dst) memcpy(f + 4, dst, 6);
    memcpy(f + 10, src ? src : bssid, 6);
    memcpy(f + 16, src ? src : bssid, 6);
    return n;
}

size_t marauder_build_beacon(
    uint8_t* buf,
    size_t cap,
    const char* ssid,
    const uint8_t* src,
    uint8_t channel) {
    if(!buf || !src) return 0;
    if(!ssid) ssid = "";
    size_t ssid_len = strlen(ssid);
    if(ssid_len > MARAUDER_SSID_MAX_LEN) ssid_len = MARAUDER_SSID_MAX_LEN;
    if(cap < BEACON_HEAD_LEN + ssid_len + BEACON_TAIL_LEN) return 0;

    static const uint8_t rates[8] = {0x82, 0x84, 0x8b, 0x96, 0x24, 0x30, 0x48, 0x6c};

    uint8_t* f = buf;
    size_t n = 0;
    f[n++] = 0x80; /* management, beacon */
    f[n++] = 0x00;
    f[n++] = 0x00; /* duration */
    f[n++] = 0x00;
    memset(f + n, 0xFF, 6); /* addr1: broadcast */
    n += 6;
    memcpy(f + n, src, 6); /* addr2: BSSID */
    n += 6;
    memcpy(f + n, src, 6); /* addr3: BSSID */
    n += 6;
    f[n++] = 0x00; /* sequence */
    f[n++] = 0x00;
    memset(f + n, 0x00, 8); /* timestamp */
    n += 8;
    f[n++] = 0x64; /* beacon interval, 100 TU */
    f[n++] = 0x00;
    f[n++] = 0x01; /* capability: ESS */
    f[n++] = 0x04;
    f[n++] = 0x00; /* SSID element */
    f[n++] = (uint8_t)ssid_len;
    memcpy(f + n, ssid, ssid_len);
    n += ssid_len;
    f[n++] = 0x01; /* supported rates */
    f[n++] = 0x08;
    memcpy(f + n, rates, sizeof(rates));
    n += sizeof(rates);
    f[n++] = 0x03; /* DS parameter set */
    f[n++] = 0x01;
    f[n++] = channel;
    return n;
}

size_t marauder_build_probe(uint8_t* buf, size_t cap, const char* ssid, const uint8_t* src) {
    if(!buf || !src) return 0;
    size_t ssid_len = ssid ? strlen(ssid) : 0;
    if(ssid_len > MARAUDER_SSID_MAX_LEN) ssid_len = MARAUDER_SSID_MAX_LEN;
    const size_t need = 24 + 2 + ssid_len + 10;
    if(cap < need) return 0;

    static const uint8_t rates[8] = {0x82, 0x84, 0x8b, 0x96, 0x24, 0x30, 0x48, 0x6c};

    uint8_t* f = buf;
    size_t n = 0;
    f[n++] = 0x40; /* management, probe request */
    f[n++] = 0x00;
    f[n++] = 0x00; /* duration */
    f[n++] = 0x00;
    memset(f + n, 0xFF, 6); /* addr1: broadcast */
    n += 6;
    memcpy(f + n, src, 6); /* addr2 */
    n += 6;
    memset(f + n, 0xFF, 6); /* addr3: broadcast */
    n += 6;
    f[n++] = 0x00; /* sequence */
    f[n++] = 0x00;
    f[n++] = 0x00; /* SSID element */
    f[n++] = (uint8_t)ssid_len;
    if(ssid_len) {
        memcpy(f + n, ssid, ssid_len);
        n += ssid_len;
    }
    f[n++] = 0x01; /* supported rates */
    f[n++] = 0x08;
    memcpy(f + n, rates, sizeof(rates));
    n += sizeof(rates);
    return n;
}

uint32_t marauder_pcap_payload_len(uint32_t sig_len, uint8_t rx_state) {
    if(rx_state != 0) return 0;
    if(sig_len < 4 + 24) return 0; /* FCS + the shortest 802.11 header */
    const uint32_t len = sig_len - 4;
    if(len > MARAUDER_PCAP_MAX_FRAME) return 0;
    return len;
}

void marauder_pcap_global_header(uint8_t out[24]) {
    memset(out, 0, 24);
    const uint32_t magic = 0xa1b2c3d4u;
    const uint16_t major = 2;
    const uint16_t minor = 4;
    const uint32_t snaplen = 65535;
    const uint32_t linktype = MARAUDER_PCAP_LINKTYPE;
    memcpy(out + 0, &magic, 4);
    memcpy(out + 4, &major, 2);
    memcpy(out + 6, &minor, 2);
    memcpy(out + 16, &snaplen, 4);
    memcpy(out + 20, &linktype, 4);
}

void marauder_pcap_record_header(uint8_t out[16], uint32_t sec, uint32_t usec, uint32_t len) {
    memcpy(out + 0, &sec, 4);
    memcpy(out + 4, &usec, 4);
    memcpy(out + 8, &len, 4);
    memcpy(out + 12, &len, 4);
}

/* ---- virtual serial channel ---- */

void marauder_ring_init(MarauderSerialRing* ring, uint8_t* buffer, size_t capacity) {
    if(!ring) return;
    ring->buffer = buffer;
    ring->capacity = buffer ? capacity : 0;
    ring->head = 0;
    ring->tail = 0;
    ring->delivering = false;
}

void marauder_ring_put(MarauderSerialRing* ring, const uint8_t* data, size_t len) {
    if(!ring || !ring->buffer || !ring->capacity || !data) return;
    /* Only the newest capacity bytes can survive, skip the rest early */
    if(len > ring->capacity) {
        data += len - ring->capacity;
        ring->tail = ring->head; /* everything queued is older, drop it */
        len = ring->capacity;
    }
    for(size_t i = 0; i < len; i++) {
        if(ring->head - ring->tail >= ring->capacity) ring->tail++;
        ring->buffer[ring->head % ring->capacity] = data[i];
        ring->head++;
    }
}

size_t marauder_ring_queued(const MarauderSerialRing* ring) {
    if(!ring) return 0;
    return ring->head - ring->tail;
}

size_t marauder_ring_available(const MarauderSerialRing* ring) {
    if(!ring || !ring->delivering) return 0;
    return marauder_ring_queued(ring);
}

void marauder_ring_clear(MarauderSerialRing* ring) {
    if(!ring) return;
    ring->tail = ring->head;
}

uint8_t marauder_ring_get(MarauderSerialRing* ring) {
    if(!ring || ring->head == ring->tail) return 0;
    const uint8_t byte = ring->buffer[ring->tail % ring->capacity];
    ring->tail++;
    return byte;
}

bool marauder_serial_is_owner(const char* appid, bool has_callback) {
    if(!has_callback) return false;
    if(!appid) return true;
    /* Apps that expect an external ESP board on this port. Their channel stays dead. */
    static const char* const external_board_apps[] = {
        "evil_portal",
        "co2_logger",
        "can_commander",
        "dap_link",
        "esp_flasher",
        "esp8266_deauth",
        "camera_suite",
        "flip_tdi",
        "flip_downloader",
        "flip_library",
        "flip_map",
        "flip_social",
        "flip_telegram",
        "flip_trader",
        "flip_weather",
        "flip_wifi",
        "uart_echo",
        "expansion_test",
    };
    for(size_t i = 0; i < sizeof(external_board_apps) / sizeof(external_board_apps[0]); i++) {
        if(strcmp(appid, external_board_apps[i]) == 0) return false;
    }
    return true;
}
