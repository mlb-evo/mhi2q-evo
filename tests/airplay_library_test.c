/* Shared library only: independent literal wire vectors, no receiver state. */
#include "../src/carplay_manager/airplay/http.h"
#include "../src/carplay_manager/airplay/plist.h"
#include "../src/carplay_manager/airplay/clock.h"
#include "../src/carplay_manager/airplay/control_records.h"
#include "../src/common/airplay/stream.h"
#include <assert.h>
#include <string.h>

int main(void) {
    const unsigned char request[] =
        "SETUP /stream RTSP/1.0\r\nCSeq: 7\r\nContent-Length: 3\r\n\r\nabc";
    struct ap_http_request parsed;
    assert(ap_http_parse(request, sizeof(request) - 1, &parsed) == 1);
    assert(!strcmp(parsed.method, "SETUP") && !strcmp(parsed.path, "/stream"));
    assert(!strcmp(parsed.cseq, "7") && parsed.body == 3 && !parsed.response);
    assert(ap_http_parse(request, sizeof(request) - 2, &parsed) == 0);

    const unsigned char parameters[] =
        "SET_PARAMETER /session RTSP/1.0\r\nContent-Type: Text/Parameters; charset=utf-8\r\n"
        "Content-Length: 0\r\n\r\n";
    assert(ap_http_parse(parameters, sizeof(parameters) - 1, &parsed) == 1);
    assert(!strcmp(parsed.content_type, "Text/Parameters; charset=utf-8"));
    const unsigned char duplicate_type[] =
        "POST /info RTSP/1.0\r\nContent-Type: a\r\nContent-Type: b\r\n\r\n";
    assert(ap_http_parse(duplicate_type, sizeof(duplicate_type) - 1, &parsed) == -1);
    /* X-Apple-StreamID: absent by default, case-insensitive name, bounded
     * decimal; malformed or repeated values mark it invalid without failing
     * the message (legacy routes ignore it). */
    assert(ap_http_parse(request, sizeof(request) - 1, &parsed) == 1 &&
           parsed.stream_id_state == AP_HTTP_STREAM_ID_ABSENT && !parsed.stream_id);
    const unsigned char bound[] =
        "POST /command RTSP/1.0\r\nCSeq: 4\r\nx-APPLE-streamid:  18446744073709551615 \r\n\r\n";
    assert(ap_http_parse(bound, sizeof(bound) - 1, &parsed) == 1 &&
           parsed.stream_id_state == AP_HTTP_STREAM_ID_VALID && parsed.stream_id == UINT64_MAX);
    const unsigned char *const invalid_ids[] = {
        (const unsigned char
             *)"POST /command HTTP/1.1\r\nX-Apple-StreamID: 18446744073709551616\r\n\r\n",
        (const unsigned char *)"POST /command HTTP/1.1\r\nX-Apple-StreamID: -3\r\n\r\n",
        (const unsigned char *)"POST /command HTTP/1.1\r\nX-Apple-StreamID: 3x\r\n\r\n",
        (const unsigned char *)"POST /command HTTP/1.1\r\nX-Apple-StreamID:\r\n\r\n",
        (const unsigned char
             *)"POST /command RTSP/1.0\r\nX-Apple-StreamID: 3\r\nX-Apple-StreamID: 3\r\n\r\n"};
    for (unsigned i = 0; i < sizeof(invalid_ids) / sizeof(invalid_ids[0]); ++i) {
        size_t n = strlen((const char *)invalid_ids[i]);
        assert(ap_http_parse(invalid_ids[i], n, &parsed) == 1 &&
               parsed.stream_id_state == AP_HTTP_STREAM_ID_INVALID && !parsed.stream_id);
    }
    assert(ap_http_path_is("rtsp://host/session/INFO", "/info"));
    assert(ap_http_path_is("/command", "/command"));
    assert(!ap_http_path_is("/notinfo", "/info"));
    assert(!ap_http_path_is("/info?extra", "/info"));

    const unsigned char stamp[] = {1, 2, 3, 4, 5, 6, 7, 8};
    unsigned char encoded[8];
    airplay_clock_write_stamp(encoded, UINT64_C(0x0102030405060708));
    assert(!memcmp(encoded, stamp, sizeof(stamp)));
    assert(airplay_clock_read_stamp(stamp) == UINT64_C(0x0102030405060708));
    struct airplay_clock clock = {0};
    clock.mono_ns = UINT64_C(1000000000);
    clock.ntp = UINT64_C(0xffffffff80000000);
    assert(airplay_clock_ntp(&clock, UINT64_C(2000000000)) == UINT64_C(0x0000000080000000));
    assert(airplay_clock_difference(UINT64_C(0x0000000080000000), UINT64_C(0xffffffff80000000)) ==
           1.0);
    assert(airplay_clock_difference(UINT64_C(0xffffffff80000000), UINT64_C(0x0000000080000000)) ==
           -1.0);
    /* Timing request/reply: independent literal 32-byte vectors. */
    {
        struct airplay_clock fixed = {0};
        fixed.initialized = 1;
        fixed.mono_ns = UINT64_C(1000000000);
        fixed.ntp = UINT64_C(0x0000000100000000);
        unsigned char request[32] = {0x80, 0xd2, 0x00, 0x07, 0,    0,    0,    0,    0,    0,   0,
                                     0,    0,    0,    0,    0,    0,    0,    0,    0,    0,   0,
                                     0,    0,    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
        const unsigned char reply[32] = {
            0x80, 0xd3, 0x00, 0x07, 0,    0, 0, 0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
            0,    0,    0,    0x02, 0x80, 0, 0, 0, 0,    0,    0,    0x02, 0x80, 0,    0,    0};
        assert(airplay_clock_timing_type(request, sizeof(request)) == 210);
        assert(!airplay_clock_timing_type(request, sizeof(request) - 1));
        request[2] = 1;
        assert(!airplay_clock_timing_type(request, sizeof(request)));
        request[2] = 0;
        assert(!airplay_clock_timing_reply(&fixed, request, UINT64_C(999999999)));
        assert(airplay_clock_timing_reply(&fixed, request, UINT64_C(2500000000)));
        assert(!memcmp(request, reply, sizeof(reply)));
        assert(airplay_clock_timing_type(request, sizeof(request)) == 211);
        /* Receiver-side request: literal header, now as transmit, pending set
         * but not yet valid (the caller marks it after a successful send). */
        const unsigned char outgoing[32] = {0x80, 0xd2, 0x00, 0x07, 0, 0,    0,    0, 0, 0, 0,
                                            0,    0,    0,    0,    0, 0,    0,    0, 0, 0, 0,
                                            0,    0,    0,    0,    0, 0x02, 0x80, 0, 0, 0};
        unsigned char built[32];
        memset(built, 0xa5, sizeof(built));
        fixed.pending_valid = 1;
        assert(!airplay_clock_timing_request(&fixed, built, UINT64_C(999999999)));
        assert(airplay_clock_timing_request(&fixed, built, UINT64_C(2500000000)));
        assert(!memcmp(built, outgoing, sizeof(outgoing)));
        assert(fixed.pending == UINT64_C(0x0000000280000000) && !fixed.pending_valid);
        /* Two answered rounds step the clock to the peer: offset +100 s. */
        assert(airplay_clock_init(&fixed));
        fixed.mono_ns = UINT64_C(1000000000);
        fixed.ntp = UINT64_C(0x0000000100000000);
        for (unsigned round = 0; round < AP_CLOCK_PICK_COUNT; ++round) {
            uint64_t ns = UINT64_C(3000000000) + round * UINT64_C(1000000000);
            unsigned char answer[32];
            assert(airplay_clock_timing_request(&fixed, built, ns));
            fixed.pending_valid = 1;
            uint64_t sent = fixed.pending, peer = sent + UINT64_C(100) * AP_TIME_NTP_SCALE;
            memcpy(answer, built, sizeof(answer));
            answer[1] = 0xd3;
            airplay_clock_write_stamp(answer + 8, sent);
            airplay_clock_write_stamp(answer + 16, peer);
            airplay_clock_write_stamp(answer + 24, peer);
            airplay_clock_adjust(&fixed, answer, ns);
        }
        assert(fixed.synced);
        assert(airplay_clock_ntp(&fixed, UINT64_C(1000000000)) ==
               UINT64_C(0x0000000100000000) + UINT64_C(100) * AP_TIME_NTP_SCALE);
    }
    assert(airplay_clock_init(&clock) && clock.initialized);

    const unsigned char plist[] = {
        0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd1, 0x01, 0x02, 0x5a, 0x74, 0x69, 0x6d,
        0x69, 0x6e, 0x67, 0x50, 0x6f, 0x72, 0x74, 0x11, 0x04, 0xd2, 0x08, 0x0b, 0x16, 0,    0,
        0,    0,    0,    0,    0x01, 0x01, 0,    0,    0,    0,    0,    0,    0,    0x03, 0,
        0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0x19};
    struct bp_view view;
    unsigned value;
    uint64_t port;
    assert(bp_open(&view, plist, sizeof(plist)));
    assert(bp_dict(&view, view.root, "timingPort", &value) && bp_uint(&view, value, &port));
    assert(port == 1234);
    unsigned kind, key_ref, value_ref;
    size_t entries;
    assert(bp_object_info(&view, view.root, &kind, &entries) && kind == 13 && entries == 1);
    assert(bp_dict_at(&view, view.root, 0, &key_ref, &value_ref) && value_ref == value);
    const unsigned char *field;
    size_t field_size;
    assert(bp_bytes(&view, key_ref, 5, &field, &field_size));
    assert(field_size == 10 && !memcmp(field, "timingPort", 10));
    assert(!bp_dict_at(&view, view.root, 1, &key_ref, &value_ref));
    assert(!bp_object_info(&view, view.count, &kind, &entries));

    /* Python cryptography ChaCha20Poly1305: key 00..1f, nonce zero, AAD 0500. */
    const unsigned char record[] = {0x05, 0x00, 0x70, 0xdd, 0x2e, 0x5d, 0xc2, 0x3d,
                                    0x8d, 0xa1, 0x3b, 0xd2, 0x70, 0x66, 0x1c, 0x4a,
                                    0xc2, 0x73, 0xd1, 0xc6, 0xa2, 0x0f, 0x9f};
    unsigned char key[32], sealed[sizeof(record)], plain[5];
    for (unsigned i = 0; i < sizeof(key); i++) {
        key[i] = (unsigned char)i;
    }
    struct ap_record_cipher cipher;
    size_t used, count;
    ap_record_init(&cipher, key, key);
    assert(
        ap_record_seal(&cipher, (const unsigned char *)"hello", 5, sealed, sizeof(sealed), &used));
    assert(used == sizeof(record) && !memcmp(sealed, record, used));
    assert(ap_record_open(&cipher, record, sizeof(record) - 1, plain, sizeof(plain), &used,
                          &count) == 0);
    assert(ap_record_open(&cipher, record, sizeof(record), plain, sizeof(plain), &used, &count) ==
           1);
    assert(count == 5 && used == sizeof(record) && !memcmp(plain, "hello", count));
    ap_record_init(&cipher, key, key);
    sealed[sizeof(sealed) - 1] ^= 1;
    assert(ap_record_open(&cipher, sealed, sizeof(sealed), plain, sizeof(plain), &used, &count) ==
           -1);
    assert(cipher.failed && !count && !used);
    return 0;
}
