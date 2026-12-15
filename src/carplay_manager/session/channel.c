#include "channel.h"
#include "parameter.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include "../../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <limits.h>
#include <string.h>
static void failure(struct cp_channel *c, enum cp_io io, int error, int write) {
    c->diagnostic.io_error = error;
    c->diagnostic.failure = io == CP_IO_CLOSED    ? (write ? "zero_write" : "peer_eof")
                            : error == ECONNRESET ? "peer_reset"
                            : write               ? "write_error"
                                                  : "read_error";
}
static void sealed_from_input(struct cp_channel *c) {
    memcpy(c->sealed + c->sealed_n, c->input, c->input_n);
    c->sealed_n += c->input_n;
    crypto_wipe(c->input, c->input_n);
    c->input_n = 0;
    c->secure_pending = 0;
}
static void release_resource(struct cp_channel *c) {
    if (c->resource) {
        crypto_wipe(c->resource, c->input_n);
        free(c->resource);
        c->resource = NULL;
        c->resource_capacity = 0;
    }
}
void cp_channel_clear(struct cp_channel *c) {
    release_resource(c);
    crypto_wipe(c, sizeof(*c));
    c->fd = -1;
}
void cp_channel_secure(struct cp_channel *c, const unsigned char read[AP_RECORD_KEY_BYTES],
                       const unsigned char write[AP_RECORD_KEY_BYTES]) {
    ap_record_init(&c->cipher, read, write);
    c->encrypted = 1;
    c->secure_pending = 1;
    if (!c->input_n) {
        sealed_from_input(c);
    }
}
enum cp_io cp_channel_read(struct cp_channel *c, uint64_t now, int *error) {
    unsigned char *at = c->encrypted ? c->sealed + c->sealed_n : cp_channel_data(c) + c->input_n;
    size_t room =
        c->encrypted ? sizeof(c->sealed) - c->sealed_n : cp_channel_capacity(c) - c->input_n;
    size_t n;
    if (!room) {
        *error = EMSGSIZE;
        return CP_IO_ERROR;
    }
    enum cp_io io = cp_io_recv(c->fd, at, room, &n, error);
    if (io == CP_IO_DONE) {
        c->diagnostic.rx_bytes += (uint64_t)n;
        c->diagnostic.last_rx_ms = now;
        *(c->encrypted ? &c->sealed_n : &c->input_n) += n;
    } else if (io == CP_IO_AGAIN) {
        ++c->diagnostic.read_retries;
    } else {
        failure(c, io, *error, 0);
    }
    return io;
}
enum cp_channel_input cp_channel_next(struct cp_channel *c, struct ap_http_request *q) {
    for (;;) {
        int rc = (c->allow_resources || c->resource)
                     ? ap_http_parse_resource(cp_channel_data(c), c->input_n, q)
                     : ap_http_parse(c->input, c->input_n, q);
        if (!rc && !c->resource && q->total > sizeof(c->input)) {
            c->resource_capacity = q->total + sizeof(c->input);
            c->resource = malloc(c->resource_capacity);
            if (!c->resource) {
                return CP_CHANNEL_OVERFLOW;
            }
            memcpy(c->resource, c->input, c->input_n);
            crypto_wipe(c->input, c->input_n);
        }
        if (rc) {
            return rc > 0 ? CP_CHANNEL_REQUEST : CP_CHANNEL_MALFORMED;
        }
        if (!c->encrypted || c->secure_pending) {
            return c->input_n == cp_channel_capacity(c) ? CP_CHANNEL_OVERFLOW
                                                        : CP_CHANNEL_INCOMPLETE;
        }
        /* Open one more record, straight into the input, only while a
         * request is incomplete. */
        size_t room = cp_channel_capacity(c) - c->input_n, used, n;
        if (c->sealed_n >= AP_RECORD_LENGTH_BYTES &&
            ((size_t)c->sealed[0] | (size_t)c->sealed[1] << CHAR_BIT) > room) {
            return CP_CHANNEL_OVERFLOW;
        }
        rc = ap_record_open(&c->cipher, c->sealed, c->sealed_n, cp_channel_data(c) + c->input_n,
                            room, &used, &n);
        if (rc <= 0) {
            return rc < 0 ? CP_CHANNEL_MALFORMED : CP_CHANNEL_INCOMPLETE;
        }
        c->input_n += n;
        cp_io_consume(c->sealed, sizeof(c->sealed), &c->sealed_n, used);
    }
}
void cp_channel_consume(struct cp_channel *c, const struct ap_http_request *q) {
    if (c->resource) {
        size_t left = c->input_n - q->total;
        memcpy(c->input, c->resource + q->total, left);
        release_resource(c);
        c->input_n = left;
    } else {
        cp_io_consume(c->input, sizeof(c->input), &c->input_n, q->total);
    }
    if (c->secure_pending) {
        /* Bytes after the request that started the record layer are sealed. */
        sealed_from_input(c);
    }
}
int cp_channel_queue(struct cp_channel *c, const void *bytes, size_t n) {
    const unsigned char *p = bytes;
    size_t at = 0, written;
    if (!n) {
        return 1;
    }
    if (!c->encrypted) {
        if (!cp_io_append(c->tx, sizeof(c->tx), &c->tx_n, &c->tx_at, p, n)) {
            return 0;
        }
    } else {
        cp_io_compact(c->tx, &c->tx_n, &c->tx_at);
        while (at < n) {
            size_t chunk = n - at < AP_RECORD_TX_MAX_BYTES ? n - at : AP_RECORD_TX_MAX_BYTES;
            if (!ap_record_seal(&c->cipher, p + at, chunk, c->tx + c->tx_n, sizeof(c->tx) - c->tx_n,
                                &written)) {
                return 0;
            }
            c->tx_n += written;
            at += chunk;
        }
    }
    if (c->tx_n > c->diagnostic.tx_peak) {
        c->diagnostic.tx_peak = c->tx_n;
    }
    return 1;
}
int cp_channel_reply(struct cp_channel *c, const struct ap_http_request *q, unsigned status,
                     const char *type, const void *body, size_t n) {
    char head[CP_CHANNEL_REPLY_HEADER_BYTES];
    int count = snprintf(
        head, sizeof(head),
        AP_HTTP_RTSP_VERSION
        " %u %s\r\nCSeq: %s\r\n%sContent-Length: %lu\r\nContent-Type: %s\r\n\r\n",
        status, status == AP_HTTP_RESPONSE_OK ? CP_CHANNEL_REASON_OK : CP_CHANNEL_REASON_ERROR,
        q->cseq[0] ? q->cseq : "0",
        !strcmp(q->method, AP_HTTP_METHOD_OPTIONS) ? "Public: " CP_SESSION_PUBLIC_METHODS "\r\n"
                                                   : "",
        (unsigned long)n, type ? type : CP_CHANNEL_TYPE_BYTES);
    return count > 0 && (size_t)count < sizeof(head) && cp_channel_queue(c, head, (size_t)count) &&
           cp_channel_queue(c, body, n);
}
struct cp_channel_history *cp_channel_history_add(struct cp_channel *c, uint64_t now) {
    struct cp_channel_history *h = &c->diagnostic.recent[c->diagnostic.next];
    memset(h, 0, sizeof(*h));
    h->at_ms = now;
    c->diagnostic.next = (c->diagnostic.next + 1) % CP_CHANNEL_HISTORY;
    if (c->diagnostic.count < CP_CHANNEL_HISTORY) {
        ++c->diagnostic.count;
    }
    return h;
}
size_t cp_channel_pending(const struct cp_channel *c) {
    return c->tx_n - c->tx_at;
}
enum cp_io cp_channel_flush(struct cp_channel *c, uint64_t now, size_t *moved, int *error) {
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    enum cp_io io = cp_io_send(c->fd, c->tx + c->tx_at, c->tx_n - c->tx_at, flags, moved, error);
    if (io == CP_IO_DONE) {
        c->diagnostic.failure = NULL;
        c->diagnostic.io_error = 0;
        c->diagnostic.tx_bytes += (uint64_t)*moved;
        c->diagnostic.last_tx_ms = now;
        c->tx_at += *moved;
        if (c->tx_at == c->tx_n) {
            c->tx_at = c->tx_n = 0;
        }
    } else if (io == CP_IO_AGAIN) {
        ++c->diagnostic.write_retries;
    } else {
        failure(c, io, *error, 1);
    }
    return io;
}
