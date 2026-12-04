#ifndef CARPLAY_BUFFERED_AUDIO_H
#define CARPLAY_BUFFERED_AUDIO_H
#include "wireless_audio_codec.h"
/* CarPlay APAP/type103, pinned research: Luka 91e301d BUFFERED_AUDIO_PATH.
 * Format indices and legacy masks are different namespaces. */
/* Negotiated packetFormatAPAP selects the TCP framing. */
enum bap_packet_format { BAP_PACKET_APAP, BAP_PACKET_RTP };
#define BAP_RTP_LENGTH_BYTES 2u
#define BAP_RTP_HEADER_BYTES 12u
#define BAP_RTP_TIMESTAMP_OFFSET 4u
#define BAP_RTP_AAD_BYTES 8u
/* 24-bit RTP sequence number in bytes 1-3 (byte 0 is the RTP flags). */
#define BAP_RTP_SEQUENCE_MASK 0xffffffu
#define BAP_RTP_SEQUENCE_MODULUS (BAP_RTP_SEQUENCE_MASK + 1u)
#define BAP_RTP_SEQUENCE_HALF (BAP_RTP_SEQUENCE_MODULUS / 2u)
#define BAP_RTP_OVERHEAD (BAP_RTP_HEADER_BYTES + BAP_TAG_BYTES + BAP_NONCE_BYTES)
#define BAP_RTP_IETF_NONCE_BYTES 12u
#define BAP_AAC_INDEX 23u
#define BAP_AAC_BOOTSTRAP_MASK 0x400000u
#define BAP_LENGTH_BYTES 4u
#define BAP_TIME_BYTES 8u
#define BAP_SCALE_BYTES 4u
#define BAP_SEQUENCE_BYTES 3u
#define BAP_HEADER_BYTES (BAP_TIME_BYTES + BAP_SCALE_BYTES + BAP_SEQUENCE_BYTES)
#define BAP_TAG_BYTES 16u
#define BAP_NONCE_BYTES 8u
#define BAP_OVERHEAD (BAP_HEADER_BYTES + BAP_TAG_BYTES + BAP_NONCE_BYTES)
#define BAP_AUDIO_AAD_OFFSET 4u
#define BAP_AUDIO_AAD_BYTES 8u
#define BAP_EXTENSION_AAD_BYTES 12u
#define BAP_ULEB_PAYLOAD_BITS 7u
#define BAP_ULEB_PAYLOAD_MASK 0x7fu
#define BAP_ULEB_MORE_MASK 0x80u
#define BAP_ULEB_FINAL_FORBIDDEN_MASK 0xfeu
#define BAP_DESCRIPTOR_MAX_DEPTH 2u
#define BAP_UINT_BITS 64u
#define BAP_UINT_TOP_SHIFT 63u
#define BAP_LOUDNESS_BYTES 12u
#define BAP_MEDIA_KIND_BYTES 1u
#define BAP_SOUNDCHECK_RECORD_BYTES 20u
#define BAP_ES_FLAGS_OFFSET 2u
#define BAP_SEQUENCE_MASK 0xffffffu
#define BAP_SEQUENCE_HALF 0x800000u
#define BAP_SEQUENCE_MODULUS 0x1000000u
/* Receiver storage policies, not codec/protocol maxima. AAC-family offer only. */
#define BAP_BUFFER_BYTES 5000000u
#define BAP_RECORD_BYTES 65536u
#define BAP_COOKIE_BYTES 256u
#define BAP_COOKIE_SLOTS 16u
#define BAP_FLUSH_SLOTS 16u
#define BAP_IO_BUDGET_BYTES 65536u
#define BAP_RECORDS_PER_TICK 16u
/* Local policy: records dropped without output (flushed, stale, empty or
 * unauthenticated) per pass. Each is still authenticated, so this bounds the
 * decryption work of one pass (~200 KB at typical AAC record sizes). */
#define BAP_DROPS_PER_TICK 512u
#define BAP_CONTROL_BYTES (BAP_COOKIE_BYTES + 128u)
#define BAP_ASYNC_REPLY_MS 1000u
#define BAP_METHOD_COOKIE "SETMAGICCOOKIE"
#define BAP_METHOD_ANCHOR "GETANCHOR"
#define BAP_METHOD_RATE "SETRATE"
#define BAP_METHOD_RATE_ANCHOR "SETRATEANCHORTIME"
#define BAP_METHOD_FLUSH "FLUSHBUFFERED"
#define BAP_RATE_PATH "/rateandanchortime"
#define BAP_FIELD_INDEX "audioFormatIndex"
#define BAP_FIELD_EXTENDED "audioOutputFormatsExtended"
#define BAP_FIELD_KEY "shk"
#define BAP_FIELD_PACKET_FORMAT "packetFormatAPAP"
#define BAP_FIELD_SPF "spf"
#define BAP_FIELD_IS_MEDIA "isMedia"
#define BAP_FIELD_MODE "audioMode"
#define BAP_FIELD_COMPRESSION "ct"
#define BAP_COMPRESSION_AAC 4u
#define BAP_SETUP_UNUSED_PEER_PORT 0u
#define BAP_FIELD_BUFFER_SIZE "audioBufferSize"
#define BAP_FIELD_ARRIVAL_LATENCY "arrivalToRenderLatencyMs"
#define BAP_FIELD_COOKIE_ID "magicCookieID"
#define BAP_FIELD_COOKIE "magicCookie"
#define BAP_FIELD_RATE "rate"
#define BAP_FIELD_RTP_TIME "rtpTime"
#define BAP_FIELD_MEDIA_VALUE "mediaTimeValue"
#define BAP_FIELD_MEDIA_SCALE "mediaTimeScale"
#define BAP_FIELD_FIRST_AUDIBLE_VALUE "firstAudibleMediaTimeValue"
#define BAP_FIELD_FIRST_AUDIBLE_SCALE "firstAudibleMediaTimeScale"
#define BAP_FIELD_NETWORK_TIME "networkTime"
#define BAP_NETWORK_SECONDS "networkTimeSecs"
#define BAP_NETWORK_FRACTION "networkTimeFrac"
/* networkTimeFrac is a 64-bit fraction; NTP64 keeps its upper 32 bits. */
#define BAP_NETWORK_FRACTION_SHIFT 32u
#define BAP_NETWORK_TIMELINE "networkTimeTimelineID"
#define BAP_NETWORK_FLAGS "networkTimeFlags"
#define BAP_FIELD_SECONDS "Secs"
#define BAP_FIELD_FRACTION "Frac"
#define BAP_FIELD_TIMELINE "TimelineID"
#define BAP_FIELD_FLAGS "Flags"
#define BAP_FIELD_STATUS "status"
#define BAP_FIELD_FIRST_AVAILABLE_VALUE "firstAvailableMediaTimeValue"
#define BAP_FIELD_FIRST_AVAILABLE_SCALE "firstAvailableMediaTimeScale"
#define BAP_FIELD_RENDER_SECONDS "renderStartNetworkTimeSecs"
#define BAP_FIELD_RENDER_FRACTION "renderStartNetworkTimeFrac"
#define BAP_FIELD_RENDER_TIMELINE "renderStartNetworkTimeTimelineID"
#define BAP_FIELD_RENDER_FLAGS "renderStartNetworkTimeFlags"
#define BAP_FIELD_FLUSH_FROM_SEQ "flushFromSeq"
#define BAP_FIELD_FLUSH_UNTIL_SEQ "flushUntilSeq"
#define BAP_FIELD_FLUSH_FROM_VALUE "flushFromMediaTimeValue"
#define BAP_FIELD_FLUSH_FROM_SCALE "flushFromMediaTimeScale"
#define BAP_FIELD_FLUSH_UNTIL_VALUE "flushUntilMediaTimeValue"
#define BAP_FIELD_FLUSH_UNTIL_SCALE "flushUntilMediaTimeScale"
/* Legacy RTP framing (packetFormatAPAP=false): the phone's control carries RTP
 * timestamps instead of media time. Captured on P5092 USB 2026-12-02:
 * SETRATE {rate, rtpTime} and FLUSHBUFFERED {flushUntilSeq, flushUntilTS};
 * the From pair follows Shairport Sync's buffered handler. */
#define BAP_FIELD_FLUSH_FROM_TS "flushFromTS"
#define BAP_FIELD_FLUSH_UNTIL_TS "flushUntilTS"
enum bap_tlv {
    BAP_TLV_END = 0,
    BAP_TLV_FORMAT = 2,
    BAP_TLV_TRIM_START = 4,
    BAP_TLV_TRIM_END = 5,
    BAP_TLV_SOUNDCHECK = 7,
    BAP_TLV_SPF = 8,
    BAP_TLV_TRANSITION = 10,
    BAP_TLV_LOUDNESS = 11,
    BAP_TLV_MEDIA_KIND = 12,
    BAP_TLV_COOKIE_ID = 17,
    BAP_TLV_COOKIE = 18,
    BAP_TLV_SOURCE_FORMAT = 20
};
enum {
    BAP_ES_DESCRIPTOR = 3,
    BAP_DECODER_DESCRIPTOR = 4,
    BAP_ASC_DESCRIPTOR = 5,
    BAP_SL_DESCRIPTOR = 6,
    BAP_ES_HEADER_BYTES = 3,
    BAP_DECODER_HEADER_BYTES = 13,
    BAP_DESCRIPTOR_LENGTH_BYTES = 4,
    BAP_MPEG4_AUDIO = 0x40,
    BAP_ES_DEPENDENCY_FLAG = 0x80,
    BAP_ES_URL_FLAG = 0x40,
    BAP_ES_OCR_FLAG = 0x20
};
enum bap_command_kind { BAP_SET_COOKIE = 1, BAP_SET_RATE, BAP_FLUSH };
struct bap_command {
    uint64_t request_id, due_ms, cookie_id;
    int64_t media_sample, from_sample, until_sample;
    uint32_t kind, rate, has_from, has_until, cookie_bytes;
    unsigned char cookie[BAP_COOKIE_BYTES];
    int64_t first_sample;
    uint32_t first_present;
    /* RTP flush only: from/until are 24-bit sequence numbers, not samples. */
    uint32_t by_sequence;
};
struct bap_packet {
    int64_t sample;
    uint32_t sequence;
    const unsigned char *unit, *cookie;
    size_t unit_bytes, cookie_bytes;
    uint64_t cookie_id;
    unsigned cookie_id_present, trim_start, trim_end;
};
uint64_t bap_be(const unsigned char *, unsigned);
/* Overflow-checked signed media time to 48-kHz samples. */
int bap_samples(int64_t value, uint32_t scale, int64_t *out);
/* Original 64-bit-counter ChaCha20-Poly1305. No state changes before auth. */
int bap_open(const unsigned char key[32], const unsigned char *, size_t,
             unsigned char plain[BAP_RECORD_BYTES], struct bap_packet *);
int bap_rtp_open(const unsigned char key[32], const unsigned char *, size_t,
                 unsigned char plain[BAP_RECORD_BYTES], struct bap_packet *);
/* Walk MPEG-4 descriptors; accepts only the implemented ASC 1190. */
int bap_aac_cookie(const unsigned char *, size_t);
#endif
