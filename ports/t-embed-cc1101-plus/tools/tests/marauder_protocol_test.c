/**
 * @file marauder_protocol_test.c
 * Host regression test for components/furi_hal_tembed/wifi_marauder_protocol.c
 *
 * Run with tools/test_marauder_protocol.py. Every check maps to a bug that was fixed after
 * the first Wi-Fi Marauder pass, or to the exact bytes the app depends on.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wifi_marauder_protocol.h"

static unsigned failures;
static unsigned checks;

#define CHECK(expr)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if(!(expr)) {                                                        \
            failures++;                                                      \
            fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #expr); \
        }                                                                    \
    } while(0)

static const uint8_t mac_ap[6] = {0xAA, 0xBB, 0xCC, 0x00, 0x11, 0x22};
static const uint8_t mac_sta[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01};
static const uint8_t mac_src[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};

/* ---- MAC ---- */

static void test_mac(void) {
    uint8_t mac[6];
    CHECK(marauder_parse_mac("AA:bb:C0:00:11:22", mac));
    CHECK(memcmp(mac, "\xAA\xBB\xC0\x00\x11\x22", 6) == 0);

    CHECK(!marauder_parse_mac(NULL, mac));
    CHECK(!marauder_parse_mac("", mac));
    CHECK(!marauder_parse_mac("AA:BB:CC:DD:EE", mac));
    CHECK(!marauder_parse_mac("AA:BB:CC:DD:EE:GG", mac));
    CHECK(!marauder_parse_mac("AA-BB-CC-DD-EE-FF", mac));
    CHECK(!marauder_parse_mac("AABBCCDDEEFF", mac));
}

/* ---- attack parsing ---- */

static void test_attack_types(void) {
    MarauderAttack a;

    CHECK(marauder_parse_attack("-t deauth", &a) && a.type == MarauderAttackDeauth);
    CHECK(marauder_parse_attack("deauth", &a) && a.type == MarauderAttackDeauth);
    CHECK(marauder_parse_attack("  -t   deauth  ", &a) && a.type == MarauderAttackDeauth);
    CHECK(marauder_parse_attack("-t rickroll", &a) && a.type == MarauderAttackRickroll);
    CHECK(marauder_parse_attack("-t probe", &a) && a.type == MarauderAttackProbe);
    CHECK(!marauder_parse_attack(NULL, &a) && a.type == MarauderAttackNone);
    CHECK(!marauder_parse_attack("-t sae", &a));
    CHECK(!marauder_parse_attack("-t csa", &a));
    CHECK(!marauder_parse_attack("-t", &a));
    /* Prefixes must not match: "probe" is not "probewhatever" */
    CHECK(!marauder_parse_attack("-t probewhatever", &a));
}

static void test_attack_beacon_sources(void) {
    MarauderAttack a;

    CHECK(marauder_parse_attack("-t beacon -a", &a));
    CHECK(a.ap_list && !a.ssid_list && !a.random);

    CHECK(marauder_parse_attack("-t beacon -l", &a));
    CHECK(!a.ap_list && a.ssid_list && !a.random);

    CHECK(marauder_parse_attack("-t beacon -r", &a));
    CHECK(a.random && !a.ap_list);

    /* A bare beacon command falls back to the SSID list, never to nothing */
    CHECK(marauder_parse_attack("-t beacon", &a));
    CHECK(a.ssid_list);
}

static void test_attack_targeted_deauth(void) {
    MarauderAttack a;

    /* "Targeted attacks -> deauth": a channel only */
    CHECK(marauder_parse_attack("-t deauth -c", &a));
    CHECK(a.type == MarauderAttackDeauth);
    CHECK(a.channel == 0);
    CHECK(!a.has_src && !a.has_dst);

    CHECK(marauder_parse_attack("-t deauth -c 6", &a));
    CHECK(a.channel == 6);

    /* The app sends "attack -t deauth -s <src> -d <dst>" */
    CHECK(marauder_parse_attack("-t deauth -s 00:11:22:33:44:55 -d DE:AD:BE:EF:00:01", &a));
    CHECK(a.has_src && a.has_dst);
    CHECK(memcmp(a.src, mac_src, 6) == 0);
    CHECK(memcmp(a.dst, mac_sta, 6) == 0);

    /* Without the space, the app's text input can produce that */
    CHECK(marauder_parse_attack("-t deauth -s00:11:22:33:44:55", &a));

    /* A broken MAC is "absent", not a match */
    CHECK(marauder_parse_attack("-t deauth -s nonsense -d", &a));
    CHECK(!a.has_src && !a.has_dst);

    /* Channel out of range is ignored rather than clamped */
    CHECK(marauder_parse_attack("-t deauth -c 99", &a));
    CHECK(a.channel == 0);
    CHECK(marauder_parse_attack("-t deauth -c 0", &a));
    CHECK(a.channel == 0);
}

/* ---- list / select ---- */

static void test_list_kind(void) {
    CHECK(marauder_list_kind(NULL) == MarauderListAps);
    CHECK(marauder_list_kind("-a") == MarauderListAps);
    CHECK(marauder_list_kind("-s") == MarauderListSsids);
    CHECK(marauder_list_kind("-c") == MarauderListStations);
    CHECK(marauder_list_kind("-t") == MarauderListUnsupported);
    CHECK(marauder_list_kind("-i") == MarauderListUnsupported);
    CHECK(marauder_list_kind("-p") == MarauderListUnsupported);
    CHECK(marauder_list_kind(" all") == MarauderListUnsupported);
}

static void test_indices(void) {
    uint16_t idx[MARAUDER_MAX_INDICES];

    CHECK(marauder_parse_indices("1, 3 5", idx, 10) == 3);
    CHECK(idx[0] == 1 && idx[1] == 3 && idx[2] == 5);

    /* The script executor sends "1, 2, 3" */
    CHECK(marauder_parse_indices("1, 2, 3", idx, 10) == 3);

    CHECK(marauder_parse_indices("", idx, 10) == 0);
    CHECK(marauder_parse_indices(NULL, idx, 10) == 0);
    CHECK(marauder_parse_indices("all", idx, 10) == 0);

    /* Out of range dropped, the rest kept */
    CHECK(marauder_parse_indices("2 99 4", idx, 10) == 2);
    CHECK(idx[0] == 2 && idx[1] == 4);

    /* Bounded by the caller's count */
    CHECK(marauder_parse_indices("0 1 2 3 4", idx, 2) == 2);
    CHECK(idx[0] == 0 && idx[1] == 1);
}

static void test_ssid_valid(void) {
    char long_ssid[MARAUDER_SSID_MAX_LEN + 2];
    memset(long_ssid, 'a', MARAUDER_SSID_MAX_LEN);
    long_ssid[MARAUDER_SSID_MAX_LEN] = 'a';
    long_ssid[MARAUDER_SSID_MAX_LEN + 1] = '\0';

    CHECK(marauder_ssid_valid("Home"));
    CHECK(marauder_ssid_valid("a"));
    CHECK(!marauder_ssid_valid(""));
    CHECK(!marauder_ssid_valid(NULL));
    CHECK(!marauder_ssid_valid(long_ssid));
    CHECK(!marauder_ssid_valid("bad\nname"));
    /* The app's text input allows these, they must survive to the frame */
    CHECK(marauder_ssid_valid("caf\xc3\xa9"));
}

/* ---- frames ---- */

static void test_deauth_broadcast(void) {
    uint8_t f[64];
    const size_t n = marauder_build_deauth(f, sizeof(f), mac_ap, NULL, NULL);

    CHECK(n == 26);
    CHECK(f[0] == 0xC0 && f[1] == 0x00); /* deauthentication */
    static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(memcmp(f + 4, broadcast, 6) == 0); /* addr1 */
    CHECK(memcmp(f + 10, mac_ap, 6) == 0); /* addr2 */
    CHECK(memcmp(f + 16, mac_ap, 6) == 0); /* addr3 */
    CHECK(f[24] == 0x07 && f[25] == 0x00); /* reason 7 */

    /* Too small a buffer is refused, not overflowed */
    CHECK(marauder_build_deauth(f, 25, mac_ap, NULL, NULL) == 0);
    CHECK(marauder_build_deauth(NULL, 64, mac_ap, NULL, NULL) == 0);
    CHECK(marauder_build_deauth(f, sizeof(f), NULL, NULL, NULL) == 0);
}

static void test_deauth_targeted(void) {
    uint8_t f[64];
    const size_t n = marauder_build_deauth(f, sizeof(f), mac_ap, mac_sta, mac_src);

    CHECK(n == 26);
    CHECK(memcmp(f + 4, mac_sta, 6) == 0); /* unicast to the station */
    CHECK(memcmp(f + 10, mac_src, 6) == 0); /* spoofed source */
    CHECK(memcmp(f + 16, mac_src, 6) == 0);

    /* Only a destination given: still the AP as source */
    CHECK(marauder_build_deauth(f, sizeof(f), mac_ap, mac_sta, NULL) == 26);
    CHECK(memcmp(f + 10, mac_ap, 6) == 0);
}

static void test_beacon(void) {
    uint8_t f[128];
    const size_t n = marauder_build_beacon(f, sizeof(f), "TestSSID", mac_src, 6);

    CHECK(n == 38 + 8 + 13);
    CHECK(f[0] == 0x80); /* beacon */
    CHECK(memcmp(f + 10, mac_src, 6) == 0);
    CHECK(memcmp(f + 16, mac_src, 6) == 0);
    CHECK(f[32] == 0x64 && f[33] == 0x00); /* interval 100 TU */
    CHECK(f[34] == 0x01 && f[35] == 0x04); /* capability ESS */
    CHECK(f[36] == 0x00); /* SSID element */
    CHECK(f[37] == 8); /* SSID length */
    CHECK(memcmp(f + 38, "TestSSID", 8) == 0);
    /* Supported rates then DS parameter set with the channel last */
    CHECK(f[n - 3] == 0x03 && f[n - 2] == 0x01 && f[n - 1] == 6);

    /* Long SSID truncated to 32 */
    uint8_t long_name[MARAUDER_SSID_MAX_LEN + 5];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    CHECK(marauder_build_beacon(f, sizeof(f), (const char*)long_name, mac_src, 1) ==
          38 + MARAUDER_SSID_MAX_LEN + 13);

    /* A frame that would not fit is refused */
    CHECK(marauder_build_beacon(f, 40, "TestSSID", mac_src, 6) == 0);
    /* Exactly enough fits */
    CHECK(marauder_build_beacon(f, 38 + 8 + 13, "TestSSID", mac_src, 6) == 38 + 8 + 13);
    CHECK(marauder_build_beacon(f, 38 + 8 + 13 - 1, "TestSSID", mac_src, 6) == 0);

    /* NULL source is refused instead of dereferenced */
    CHECK(marauder_build_beacon(f, sizeof(f), "x", NULL, 6) == 0);
}

static void test_probe(void) {
    uint8_t f[128];
    const size_t n = marauder_build_probe(f, sizeof(f), "Probe", mac_src);

    CHECK(n == 24 + 2 + 5 + 10);
    CHECK(f[0] == 0x40); /* probe request */
    static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(memcmp(f + 4, broadcast, 6) == 0);
    CHECK(memcmp(f + 10, mac_src, 6) == 0);
    CHECK(memcmp(f + 16, broadcast, 6) == 0);
    CHECK(f[24] == 0x00 && f[25] == 5);
    CHECK(memcmp(f + 26, "Probe", 5) == 0);
    CHECK(f[n - 10] == 0x01 && f[n - 9] == 0x08); /* supported rates */

    /* Wildcard probe */
    const size_t wild = marauder_build_probe(f, sizeof(f), NULL, mac_src);
    CHECK(wild == 24 + 2 + 10);
    CHECK(f[24] == 0x00 && f[25] == 0x00);

    CHECK(marauder_build_probe(f, 24, "Probe", mac_src) == 0);
    CHECK(marauder_build_probe(f, sizeof(f), "Probe", NULL) == 0);
}

/* ---- buffer bounds ---- */

static void test_frame_buffer_bound(void) {
    /* The backends pass MARAUDER_FRAME_MAX byte buffers: every builder must fit its worst case */
    uint8_t f[MARAUDER_FRAME_MAX];
    char longest[MARAUDER_SSID_MAX_LEN + 1];
    memset(longest, 'W', MARAUDER_SSID_MAX_LEN);
    longest[MARAUDER_SSID_MAX_LEN] = '\0';

    CHECK(marauder_build_beacon(f, sizeof(f), longest, mac_src, 13) > 0);
    CHECK(marauder_build_probe(f, sizeof(f), longest, mac_src) > 0);
    CHECK(marauder_build_deauth(f, sizeof(f), mac_ap, mac_sta, mac_src) > 0);

    /* And not a byte more is needed than the worst frame the module claims */
    CHECK(marauder_build_beacon(f, sizeof(f), longest, mac_src, 13) <= MARAUDER_FRAME_MAX);
}

/* ---- pcap ---- */

static void test_pcap_payload_len(void) {
    /* sig_len counts the 4 byte FCS, the record does not */
    CHECK(marauder_pcap_payload_len(100, 0) == 96);
    CHECK(marauder_pcap_payload_len(60, 0) == 56);
    /* A frame that failed the FCS check is dropped */
    CHECK(marauder_pcap_payload_len(100, 0x41) == 0);
    /* Shorter than FCS + the smallest 802.11 header */
    CHECK(marauder_pcap_payload_len(27, 0) == 0);
    CHECK(marauder_pcap_payload_len(0, 0) == 0);
    /* Longer than any 802.11 MPDU */
    CHECK(marauder_pcap_payload_len(MARAUDER_PCAP_MAX_FRAME + 5, 0) == 0);
    CHECK(marauder_pcap_payload_len(MARAUDER_PCAP_MAX_FRAME + 4, 0) == MARAUDER_PCAP_MAX_FRAME);
}

static void test_pcap_headers(void) {
    uint8_t h[24];
    marauder_pcap_global_header(h);

    CHECK(h[0] == 0xd4 && h[1] == 0xc3 && h[2] == 0xb2 && h[3] == 0xa1); /* LE magic */
    CHECK(h[4] == 2 && h[5] == 0 && h[6] == 4 && h[7] == 0); /* version 2.4 */
    for(size_t i = 8; i < 16; i++) CHECK(h[i] == 0); /* thiszone, sigfigs */
    const uint32_t snaplen = (uint32_t)h[16] | (uint32_t)h[17] << 8 | (uint32_t)h[18] << 16 |
                             (uint32_t)h[19] << 24;
    CHECK(snaplen == 65535);
    const uint32_t linktype = (uint32_t)h[20] | (uint32_t)h[21] << 8 | (uint32_t)h[22] << 16 |
                              (uint32_t)h[23] << 24;
    CHECK(linktype == MARAUDER_PCAP_LINKTYPE);
    CHECK(MARAUDER_PCAP_LINKTYPE == 105); /* IEEE 802.11, what the app expects */

    uint8_t r[16];
    marauder_pcap_record_header(r, 0x11223344, 0x55667788, 0x99AABBCC);
    CHECK(r[0] == 0x44 && r[1] == 0x33 && r[2] == 0x22 && r[3] == 0x11);
    CHECK(r[4] == 0x88 && r[5] == 0x77 && r[6] == 0x66 && r[7] == 0x55);
    /* incl_len and orig_len are both the record length */
    CHECK(memcmp(r + 8, r + 12, 4) == 0);
    CHECK(r[8] == 0xCC && r[9] == 0xBB && r[10] == 0xAA && r[11] == 0x99);
}

/* ---- record size, as a pcap reader would consume it ---- */

static void test_pcap_stream_layout(void) {
    /* Global header, one record header and a 96 byte frame: the file a sniffer writes */
    uint8_t file[24 + 16 + 96];
    size_t off = 0;
    marauder_pcap_global_header(file);
    off += 24;
    const uint32_t len = marauder_pcap_payload_len(100, 0);
    marauder_pcap_record_header(file + off, 1, 2, len);
    off += 16;
    memset(file + off, 0x80, len);
    off += len;
    CHECK(off == sizeof(file));
    CHECK(len == 96);
}



/* ---- select by SSID filter (the script stage) ---- */

static void test_select_filter(void) {
    CHECK(strcmp(marauder_select_filter(NULL), "") == 0);
    CHECK(strcmp(marauder_select_filter("-a"), "") == 0);
    CHECK(strcmp(marauder_select_filter("-a -f \"RIKKU_2G\""), "RIKKU_2G") == 0);
    /* The app also sends the filter without quotes from its text input */
    CHECK(strcmp(marauder_select_filter("-a -f RIKKU_2G"), "RIKKU_2G") == 0);
    /* A trailing flag after the filter does not leak into it */
    CHECK(strcmp(marauder_select_filter("-a -f \"Home Net\" -c"), "Home Net") == 0);
    /* Empty quotes are an empty filter, not a match-all */
    CHECK(strcmp(marauder_select_filter("-a -f \"\""), "") == 0);
}

static void test_ssid_matches(void) {
    const uint8_t *rikku = (const uint8_t*)"RIKKU_2G", *neighbour = (const uint8_t*)"RIKKU-5G";
    /* Not NUL terminated in the AP record: exactly the 8 bytes */
    CHECK(marauder_ssid_matches("RIKKU_2G", rikku, 8));
    /* A part of the SSID is what the app's filter means */
    CHECK(marauder_ssid_matches("RIKKU", rikku, 8));
    /* The look-alike neighbour on 5 GHz must not match */
    CHECK(!marauder_ssid_matches("RIKKU_2G", neighbour, 8));
    /* Case sensitive, like the app's own comparison */
    CHECK(!marauder_ssid_matches("rikku_2g", rikku, 8));
    /* An empty or "all" filter names nothing here, the caller decides */
    CHECK(!marauder_ssid_matches("", rikku, 8));
    CHECK(!marauder_ssid_matches("all", rikku, 8));
    CHECK(!marauder_ssid_matches(NULL, rikku, 8));
    /* Longer than the SSID, and a hidden AP */
    CHECK(!marauder_ssid_matches("RIKKU_2G_EXT", rikku, 8));
    CHECK(!marauder_ssid_matches("RIKKU", rikku, 0));
    /* A full length SSID with no terminator after the match */
    uint8_t full[32];
    memset(full, 0, sizeof(full));
    memcpy(full, "0123456789abcdef0123456789abcdef", sizeof(full));
    CHECK(marauder_ssid_matches("456789abcdef", full, 32));
    CHECK(marauder_ssid_matches("abcdef", full, 32));
}

/* ---- virtual serial channel ---- */

static uint8_t ring_buffer[8];

static void test_ring_contract(void) {
    MarauderSerialRing ring;
    marauder_ring_init(&ring, ring_buffer, sizeof(ring_buffer));
    CHECK(marauder_ring_queued(&ring) == 0);
    /* Nothing readable before a Data event, as with the Flipper's interrupt flag */
    CHECK(marauder_ring_available(&ring) == 0);

    const uint8_t batch[] = {'a', 'b', 'c'};
    marauder_ring_put(&ring, batch, sizeof(batch));
    CHECK(marauder_ring_queued(&ring) == 3);
    CHECK(marauder_ring_available(&ring) == 0);

    /* During the callback the whole batch is readable, the pattern can_commander uses */
    ring.delivering = true;
    size_t read = 0;
    while(marauder_ring_available(&ring)) {
        const uint8_t byte = marauder_ring_get(&ring);
        if(read < sizeof(batch)) CHECK(byte == batch[read]);
        read++;
        if(read > 100) break; /* never spin */
    }
    ring.delivering = false;
    CHECK(read == sizeof(batch));
    CHECK(marauder_ring_queued(&ring) == 0);
    CHECK(marauder_ring_get(&ring) == 0); /* safe when empty */

    /* A single byte per event still works, the Marauder app's own pattern */
    const uint8_t one = 'x';
    marauder_ring_put(&ring, &one, 1);
    ring.delivering = true;
    CHECK(marauder_ring_available(&ring) == 1);
    CHECK(marauder_ring_get(&ring) == 'x');
    ring.delivering = false;
}

static void test_ring_overflow(void) {
    MarauderSerialRing ring;
    marauder_ring_init(&ring, ring_buffer, sizeof(ring_buffer));

    /* Twice the capacity: the newest bytes survive, nothing overflows the buffer */
    uint8_t big[32];
    for(size_t i = 0; i < sizeof(big); i++) big[i] = (uint8_t)i;
    marauder_ring_put(&ring, big, sizeof(big));
    CHECK(marauder_ring_queued(&ring) == sizeof(ring_buffer));
    ring.delivering = true;
    CHECK(marauder_ring_get(&ring) == big[sizeof(big) - sizeof(ring_buffer)]);
    size_t read = 1;
    while(marauder_ring_available(&ring) && read < 100) {
        (void)marauder_ring_get(&ring);
        read++;
    }
    ring.delivering = false;
    CHECK(read == sizeof(ring_buffer));

    /* Byte by byte past capacity: oldest dropped, order kept */
    for(int i = 0; i < 20; i++) {
        const uint8_t byte = (uint8_t)('A' + i);
        marauder_ring_put(&ring, &byte, 1);
    }
    CHECK(marauder_ring_queued(&ring) == sizeof(ring_buffer));
    ring.delivering = true;
    for(int i = 0; i < (int)sizeof(ring_buffer); i++) {
        CHECK(marauder_ring_get(&ring) == (uint8_t)('A' + 20 - sizeof(ring_buffer) + i));
    }
    ring.delivering = false;
    CHECK(marauder_ring_queued(&ring) == 0);
}

static void test_ring_clear(void) {
    MarauderSerialRing ring;
    marauder_ring_init(&ring, ring_buffer, sizeof(ring_buffer));
    const uint8_t data[] = {1, 2, 3, 4};
    marauder_ring_put(&ring, data, sizeof(data));
    marauder_ring_clear(&ring);
    CHECK(marauder_ring_queued(&ring) == 0);
    CHECK(marauder_ring_get(&ring) == 0);

    /* Degenerate buffers do not crash */
    MarauderSerialRing empty;
    marauder_ring_init(&empty, NULL, 0);
    marauder_ring_put(&empty, data, sizeof(data));
    CHECK(marauder_ring_queued(&empty) == 0);
    CHECK(marauder_ring_get(&empty) == 0);
    marauder_ring_clear(NULL);
    CHECK(marauder_ring_available(NULL) == 0);
}

static void test_serial_ownership(void) {
    /* The Marauder app drives the radio, whichever name the loader gave its threads */
    CHECK(marauder_serial_is_owner("esp32_wifi_marauder", true));
    CHECK(marauder_serial_is_owner("mayhem_marauder", true));
    CHECK(marauder_serial_is_owner("something_new", true));
    /* Without a callback there is nobody to answer, so no radio either */
    CHECK(!marauder_serial_is_owner("esp32_wifi_marauder", false));
    /* The apps that expect an external board on this port must not start Wi-Fi */
    CHECK(!marauder_serial_is_owner("evil_portal", true));
    CHECK(!marauder_serial_is_owner("co2_logger", true));
    CHECK(!marauder_serial_is_owner("dap_link", true));
    CHECK(!marauder_serial_is_owner("can_commander", true));
    CHECK(!marauder_serial_is_owner("esp_flasher", true));
    CHECK(!marauder_serial_is_owner("camera_suite", true));
    /* No prefix or suffix match */
    CHECK(marauder_serial_is_owner("evil_portal2", true));
    CHECK(marauder_serial_is_owner("xevil_portal", true));
    /* A thread without an appid (before the loader sets it) is not held back */
    CHECK(marauder_serial_is_owner(NULL, true));
}

int main(void) {
    test_mac();
    test_attack_types();
    test_attack_beacon_sources();
    test_attack_targeted_deauth();
    test_list_kind();
    test_indices();
    test_select_filter();
    test_ssid_matches();
    test_ssid_valid();
    test_deauth_broadcast();
    test_deauth_targeted();
    test_beacon();
    test_probe();
    test_frame_buffer_bound();
    test_pcap_payload_len();
    test_pcap_headers();
    test_pcap_stream_layout();
    test_ring_contract();
    test_ring_overflow();
    test_ring_clear();
    test_serial_ownership();

    printf("%u checks, %u failed\n", checks, failures);
    if(failures) {
        printf("PROTOCOL FAIL\n");
        return 1;
    }
    printf("PROTOCOL PASS\n");
    return 0;
}
