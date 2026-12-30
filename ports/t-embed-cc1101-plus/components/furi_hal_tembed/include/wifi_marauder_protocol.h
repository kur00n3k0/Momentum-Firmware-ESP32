/**
 * @file wifi_marauder_protocol.h
 * The parts of the native Marauder backend that do not touch `esp_wifi`
 *
 * Command parsing, 802.11 frame building and the pcap record format live here so that they
 * can be exercised on the host, see tools/tests/marauder_protocol_test.c. Nothing in this
 * file includes an ESP-IDF header.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MARAUDER_SSID_MAX_LEN   32
#define MARAUDER_MAX_INDICES    48
#define MARAUDER_PCAP_LINKTYPE  105 /* LINKTYPE_IEEE802_11 */
/* 802.11 header, sequence, timestamp, interval, capability, SSID element header with a 32 byte
 * SSID, supported rates and the DS parameter set: the largest frame this module builds */
#define MARAUDER_FRAME_MAX 96
/* A promiscuous record longer than this is not a frame the app wants (the length field is
 * 12 bits, but the largest 802.11 MPDU is 2304 + FCS) */
#define MARAUDER_PCAP_MAX_FRAME 2048u

typedef enum {
    MarauderAttackNone = 0,
    MarauderAttackDeauth,
    MarauderAttackBeacon,
    MarauderAttackProbe,
    MarauderAttackRickroll,
} MarauderAttackType;

typedef enum {
    MarauderListAps = 0,
    MarauderListSsids,
    MarauderListStations,
    MarauderListUnsupported,
} MarauderListKind;

typedef struct {
    MarauderAttackType type;
    bool ap_list; /**< -a: the SSIDs of the AP list */
    bool ssid_list; /**< -l: the SSID list */
    bool random; /**< -r: random SSIDs */
    int channel; /**< -c <channel>, 0 when absent */
    bool has_src; /**< -s <mac> */
    bool has_dst; /**< -d <mac> */
    uint8_t src[6];
    uint8_t dst[6];
} MarauderAttack;

/** @return true and the six bytes if @p text is "aa:bb:cc:dd:ee:ff" in either case */
bool marauder_parse_mac(const char* text, uint8_t mac[6]);

/**
 * @brief Parse the arguments of an `attack` command.
 *
 * @param args  everything after the word "attack", may be NULL
 * @param out   filled on success
 * @return true if the attack is one this build implements
 */
bool marauder_parse_attack(const char* args, MarauderAttack* out);

/** @brief Which list `list -x` or `select -x` asks for. */
MarauderListKind marauder_list_kind(const char* args);

/**
 * @brief Parse an index list such as "1, 3 5".
 *
 * Indices out of @p max are skipped. The word "all" yields no indices, the caller keeps
 * that meaning for itself.
 *
 * @return number of indices written
 */
size_t marauder_parse_indices(const char* args, uint16_t* out, size_t max);

/**
 * @brief Whether an SSID matches the filter of a select stage.
 *
 * The app sends `select -a -f "<text>"`, where the text is an SSID or a part of one, in
 * double quotes. Empty, `all` or a quoted-empty filter matches nothing (the caller decides
 * what an empty selection means), a case-sensitive substring match is what the app means.
 *
 * @param filter     raw text of the -f argument, may be NULL
 * @param ssid       SSID of the AP, not NUL terminated in the record, at most 32 bytes
 * @param ssid_len   length of @p ssid
 * @return true when the filter names this SSID
 */
bool marauder_ssid_matches(const char* filter, const uint8_t* ssid, size_t ssid_len);

/** @brief The SSID text of a "-f \"<text>\"" flag, "" when absent or empty. */
const char* marauder_select_filter(const char* args);

/** @brief The channel of a "-c <n>" flag, 0 when absent or outside 1 to 13. */
int marauder_parse_channel(const char* args);

/** @brief True if @p ssid fits an SSID element and is not empty of printable characters. */
bool marauder_ssid_valid(const char* ssid);

/**
 * @brief Build a deauthentication frame.
 *
 * @param buf   at least 26 bytes
 * @param cap   size of @p buf
 * @param bssid the AP, used for addr2 and addr3
 * @param dst   addr1, the station, NULL for broadcast
 * @param src   addr2 and addr3, overrides @p bssid when not NULL
 * @return frame length, 0 if it does not fit
 */
size_t marauder_build_deauth(
    uint8_t* buf,
    size_t cap,
    const uint8_t* bssid,
    const uint8_t* dst,
    const uint8_t* src);

/**
 * @brief Build a beacon frame carrying @p ssid on @p channel.
 *
 * @return frame length, 0 if it does not fit in @p cap
 */
size_t marauder_build_beacon(
    uint8_t* buf,
    size_t cap,
    const char* ssid,
    const uint8_t* src,
    uint8_t channel);

/**
 * @brief Build a probe request, with an SSID element when @p ssid is not NULL.
 *
 * @return frame length, 0 if it does not fit in @p cap
 */
size_t marauder_build_probe(uint8_t* buf, size_t cap, const char* ssid, const uint8_t* src);

/**
 * @brief The number of frame bytes a pcap record gets out of a promiscuous report.
 *
 * `rx_ctrl.sig_len` counts the FCS, and a pcap record must not: Wireshark reports every
 * frame as malformed otherwise (the same `-= 4` as ESP-IDF's simple_sniffer example).
 *
 * @param sig_len  `rx_ctrl.sig_len`
 * @param rx_state `rx_ctrl.rx_state`, non-zero means the frame failed the FCS check
 * @return 0 to drop the report, otherwise the payload length
 */
uint32_t marauder_pcap_payload_len(uint32_t sig_len, uint8_t rx_state);

/** @brief The 24 byte libpcap file header, little endian, link type 105. */
void marauder_pcap_global_header(uint8_t out[24]);

/** @brief The 16 byte libpcap record header. */
void marauder_pcap_record_header(uint8_t out[16], uint32_t sec, uint32_t usec, uint32_t len);

/* ---- virtual serial channel ---- */

/**
 * @brief The receive queue of a virtual serial channel.
 *
 * The contract a UART receive interrupt gives an app: while a Data event runs, available() is
 * true for every queued byte and get() returns the next one; outside an event nothing is
 * readable. Keeping this out of furi_hal_serial.c is what lets the host test cover it.
 */
typedef struct {
    uint8_t* buffer;
    size_t capacity;
    size_t head; /**< total bytes ever written */
    size_t tail; /**< total bytes ever read */
    bool delivering; /**< a receive callback is running */
} MarauderSerialRing;

void marauder_ring_init(MarauderSerialRing* ring, uint8_t* buffer, size_t capacity);

/** Queue a batch, dropping the oldest bytes when it does not fit (capture cannot block) */
void marauder_ring_put(MarauderSerialRing* ring, const uint8_t* data, size_t len);

/** Bytes queued, ignoring whether a callback is running */
size_t marauder_ring_queued(const MarauderSerialRing* ring);

/**
 * @brief What furi_hal_serial_async_rx_available() reports.
 *
 * @return queued bytes while a receive callback runs, 0 otherwise
 */
size_t marauder_ring_available(const MarauderSerialRing* ring);

/** Drop everything queued (the receiver is gone, or it did not read a batch) */
void marauder_ring_clear(MarauderSerialRing* ring);

/** @return the next byte, 0 when the queue is empty */
uint8_t marauder_ring_get(MarauderSerialRing* ring);

/**
 * @brief Whether a receive callback from the app with @p appid drives the Wi-Fi backend.
 *
 * The radio belongs to the Wi-Fi Marauder app, and that app has to bring it up. Rather than
 * guessing how the loader named the thread (by path, by appid, by link), everything is a
 * candidate except the apps that talk to an external board over this port: for those a
 * virtual channel must stay dead, or opening Evil Portal would start Wi-Fi and feed its
 * bytes to the Marauder parser. The backends know their appids, here they are listed.
 *
 * @param appid          the appid of the calling thread, may be NULL
 * @param has_callback   whether a receive callback was registered
 */
bool marauder_serial_is_owner(const char* appid, bool has_callback);

#ifdef __cplusplus
}
#endif
