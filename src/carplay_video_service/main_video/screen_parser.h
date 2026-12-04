#ifndef WIRELESS_SCREEN_RX_H
#define WIRELESS_SCREEN_RX_H
#include "../screen_aead.h"
#include "../../common/crypto/aes.h"
#include "../../common/carplay_video/receiver_ipc.h"
#define WSR_LIMIT (8u * 1024u * 1024u)
#define WSR_CONFIG_LIMIT 65536u
/* Synchronous sink consumes borrowed APV1 bytes before returning 1. Returning
 * 0 terminates this epoch; no queue, retry, silent drop or unbounded buffering.
 * Caller owns serialization, deadlines, socket lifecycle and decoder resources. */
typedef int (*wsr_sink)(void *, const unsigned char *, size_t);
enum wsr_error {
    WSR_OK,
    WSR_ARGUMENT,
    WSR_HEADER_KIND,
    WSR_HEADER_LENGTH,
    WSR_BODY_ALLOC,
    WSR_CONFIG_FORMAT,
    WSR_CONFIG_GEOMETRY,
    WSR_CONFIG_CHANGED,
    WSR_CONFIG_ALLOC,
    WSR_MISSING_CONFIG,
    WSR_FRAME_ALLOC,
    WSR_FRAME_VALIDATION,
    WSR_IDR_LIMIT,
    WSR_DELIVERY,
    WSR_TRUNCATED_EOF
};
/* Nonsecret snapshot survives close; frame_validation includes AEAD and NAL checks. */
struct wsr_failure {
    enum wsr_error error;
    unsigned kind_valid, kind;
    size_t header_bytes, body_bytes, body_length;
    uint64_t message_index, detected_at_ms;
    int allocation_errno;
};
const char *wsr_error_name(enum wsr_error);
struct wsr_stream {
    VSScreenAEAD codec;
    cp_aes_context aes;
    cp_aes_ctr_api aes_api;
    unsigned aes_active;
    unsigned char header[CV_FRAME_HEADER_BYTES], *body, *plain, *config;
    size_t header_n, body_n, wanted, config_n;
    unsigned width, failed, started;
    uint64_t messages, frames, idr_frames;
    unsigned last_nal_mask;
    unsigned expected_width, expected_height, idr_started, skipped;
    wsr_sink sink;
    void *context;
    struct wsr_failure failure;
};
/* Init only on a fresh/closed object with a fresh negotiated key epoch. */
int wsr_init(struct wsr_stream *, const unsigned char shared[32], uint64_t id, wsr_sink, void *);
int wsr_init_crypto(struct wsr_stream *, const struct cv_request *, wsr_sink, void *);
int wsr_feed(struct wsr_stream *, const unsigned char *, size_t);
/* Output queue was discarded before any decoder bytes were written. */
int wsr_restart_decoder_output(struct wsr_stream *);
/* Checks incomplete EOF, then releases all resources. */
int wsr_finish(struct wsr_stream *);
void wsr_close(struct wsr_stream *);
/* Strict supported avcC subset: raw record or one complete avcC box; SPS/PPS,
 * width 1/2/4. Trailing extensions/HEVC are rejected until implemented. */
int wsr_avcc(const unsigned char *, size_t, unsigned *width);
#endif
