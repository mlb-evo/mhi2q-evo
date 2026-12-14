#ifndef CARPLAY_SESSION_CHANNEL_H
#define CARPLAY_SESSION_CHANNEL_H
#include "io.h"
#include "../airplay/control_records.h"
#include "../airplay/http.h"
#include <stddef.h>
#include <stdint.h>
/* One buffered request/reply channel (control or event socket) for USB and
 * WLAN (user-approved, 2026-11-10): framed input, a queued output buffer with
 * partial writes, and an optional ChaCha record layer (WLAN pair-verify).
 * Every reply and command is queued; pipelined requests are parsed as soon as
 * they are complete (the former WLAN rule). The socket stays owned by the
 * transport: the channel never opens or closes it. */
enum {
    CP_CHANNEL_INPUT_BYTES = AP_HTTP_MAX,
    CP_CHANNEL_SEALED_BYTES = AP_RECORD_MAX_BYTES + AP_RECORD_OVERHEAD_BYTES,
    CP_CHANNEL_TX_BYTES = 2u * AP_HTTP_MAX
};
/* Reply header bound (local policy) and the reply wording WLAN has always
 * sent; the phone reads the status code. */
enum { CP_CHANNEL_REPLY_HEADER_BYTES = 512 };
#define CP_CHANNEL_REASON_OK "OK"
#define CP_CHANNEL_REASON_ERROR "Diagnostic Stop"
#define CP_CHANNEL_TYPE_BYTES "application/octet-stream"
enum cp_channel_input {
    CP_CHANNEL_REQUEST = 1,
    CP_CHANNEL_INCOMPLETE = 0,
    /* Framing or record authentication failed. */
    CP_CHANNEL_MALFORMED = -1,
    /* A record or request does not fit the input buffer. */
    CP_CHANNEL_OVERFLOW = -2
};
/* Local diagnostic budget, not a protocol retention requirement. */
enum { CP_CHANNEL_HISTORY = 12 };
/* Recent requests and replies; the transport fills names from an allowlist,
 * never paths, CSeq text, headers or bodies. */
struct cp_channel_history {
    const char *kind, *method, *route;
    uint64_t at_ms, write_end;
    size_t body_bytes;
    unsigned cseq, cseq_valid, status;
};
struct cp_channel_diagnostic {
    struct cp_channel_history recent[CP_CHANNEL_HISTORY];
    unsigned next, count;
    uint64_t rx_bytes, tx_bytes, last_rx_ms, last_tx_ms, read_retries, write_retries;
    size_t tx_peak;
    /* errno and class of the last socket failure (NULL: none). */
    int io_error;
    const char *failure;
};
struct cp_channel {
    int fd;
    unsigned encrypted, secure_pending;
    struct ap_record_cipher cipher;
    /* Optional bounded spill for negotiated Playback V2 resource replies. */
    unsigned allow_resources;
    unsigned char *resource;
    size_t resource_capacity;
    size_t input_n, sealed_n, tx_n, tx_at;
    unsigned char input[CP_CHANNEL_INPUT_BYTES], sealed[CP_CHANNEL_SEALED_BYTES],
        tx[CP_CHANNEL_TX_BYTES];
    struct cp_channel_diagnostic diagnostic;
};
static inline unsigned char *cp_channel_data(struct cp_channel *c) {
    return c->resource ? c->resource : c->input;
}
static inline size_t cp_channel_capacity(const struct cp_channel *c) {
    return c->resource ? c->resource_capacity : sizeof(c->input);
}
/* Zero-initialize before first use. Releases spill storage and wipes buffers, keys and diagnostics;
 * fd becomes -1 (not closed). */
void cp_channel_clear(struct cp_channel *);
/* Starts the record layer. Output queued from now on is sealed; input after
 * the request being handled (or all input, if none is buffered) is opened. */
void cp_channel_secure(struct cp_channel *, const unsigned char read[AP_RECORD_KEY_BYTES],
                       const unsigned char write[AP_RECORD_KEY_BYTES]);
/* One recv into the channel. CP_IO_ERROR with EMSGSIZE: the buffer is full. */
enum cp_io cp_channel_read(struct cp_channel *, uint64_t now_ms, int *error);
/* The next complete request or reply; its body is input + q->head. */
enum cp_channel_input cp_channel_next(struct cp_channel *, struct ap_http_request *);
/* Drops a handled request from the input. */
void cp_channel_consume(struct cp_channel *, const struct ap_http_request *);
/* Queues bytes for the socket (sealed when encrypted); 0 if they do not fit. */
int cp_channel_queue(struct cp_channel *, const void *, size_t);
/* Queues an RTSP/1.0 reply to q (CSeq echoed, 0 if absent; Public for
 * OPTIONS; type NULL: octet stream). One format for every queued reply. */
int cp_channel_reply(struct cp_channel *, const struct ap_http_request *q, unsigned status,
                     const char *type, const void *body, size_t);
/* Adds a history entry (the oldest is overwritten) and returns it. */
struct cp_channel_history *cp_channel_history_add(struct cp_channel *, uint64_t now_ms);
/* Queued bytes not yet written. */
size_t cp_channel_pending(const struct cp_channel *);
/* One send of the queued bytes (no SIGPIPE); *moved is the count written on
 * CP_IO_DONE. */
enum cp_io cp_channel_flush(struct cp_channel *, uint64_t now_ms, size_t *moved, int *error);
#endif
