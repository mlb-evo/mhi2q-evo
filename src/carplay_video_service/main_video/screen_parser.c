#include "screen_parser.h"
#include "geometry.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define WSR_MAX_PRE_IDR_FRAMES 120u /* Local wait bound, not a wire limit. */
static uint32_t be(const unsigned char *p, unsigned n) {
    uint32_t v = 0;
    while (n--)
        v = (v << 8) | *p++;
    return v;
}
static uint32_t le(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
int wsr_avcc(const unsigned char *p, size_t n, unsigned *width) {
    size_t at = 0, k;
    unsigned group, count, i, w;
    if (!width)
        return 0;
    *width = 0;
    if (!p || n > WSR_CONFIG_LIMIT)
        return 0;
    if (n >= 8 && !memcmp(p + 4, "avcC", 4)) {
        if (be(p, 4) != n)
            return 0;
        at = 8;
    }
    if (n - at < 7 || p[at] != 1 || (p[at + 4] & 0xfc) != 0xfc || (p[at + 5] & 0xe0) != 0xe0)
        return 0;
    w = (p[at + 4] & 3) + 1;
    count = p[at + 5] & 31;
    at += 6;
    if (w == 3 || !count)
        return 0;
    for (group = 0; group < 2; group++) {
        for (i = 0; i < count; i++) {
            if (n - at < 2)
                return 0;
            k = be(p + at, 2);
            at += 2;
            if (!k || k > n - at || (p[at] & 0x80) || (p[at] & 31) != (group ? 8u : 7u))
                return 0;
            at += k;
        }
        if (!group) {
            if (at == n || !(count = p[at++]))
                return 0;
        }
    }
    /* Exact opaque suffix observed in saved P5092 AVC config. */
    if (at != n && (n - at != 4 || memcmp(p + at, "\2\0\0\0", 4)))
        return 0;
    *width = w;
    return 1;
}
const char *wsr_error_name(enum wsr_error error) {
    switch (error) {
#define WSR_NAME(value, label)                                                                     \
    case value:                                                                                    \
        return label
        WSR_NAME(WSR_OK, "none");
        WSR_NAME(WSR_ARGUMENT, "argument");
        WSR_NAME(WSR_HEADER_KIND, "header_kind");
        WSR_NAME(WSR_HEADER_LENGTH, "header_length");
        WSR_NAME(WSR_BODY_ALLOC, "body_alloc");
        WSR_NAME(WSR_CONFIG_FORMAT, "config_format");
        WSR_NAME(WSR_CONFIG_GEOMETRY, "config_geometry");
        WSR_NAME(WSR_CONFIG_CHANGED, "config_changed");
        WSR_NAME(WSR_CONFIG_ALLOC, "config_alloc");
        WSR_NAME(WSR_MISSING_CONFIG, "missing_config");
        WSR_NAME(WSR_FRAME_ALLOC, "frame_alloc");
        WSR_NAME(WSR_FRAME_VALIDATION, "frame_validation");
        WSR_NAME(WSR_IDR_LIMIT, "idr_limit");
        WSR_NAME(WSR_DELIVERY, "delivery");
        WSR_NAME(WSR_TRUNCATED_EOF, "truncated_eof");
#undef WSR_NAME
    default:
        return "unknown";
    }
}
static int reject(struct wsr_stream *s, enum wsr_error error) {
    if (s->failure.error == WSR_OK) {
        s->failure.error = error;
        s->failure.kind_valid = s->header_n > CV_FRAME_KIND_OFFSET;
        s->failure.kind = s->failure.kind_valid ? s->header[CV_FRAME_KIND_OFFSET] : 0;
        s->failure.header_bytes = s->header_n;
        s->failure.body_bytes = s->body_n;
        s->failure.body_length = s->wanted;
        s->failure.message_index = s->messages; /* Zero-based, includes config. */
        if (error == WSR_BODY_ALLOC || error == WSR_CONFIG_ALLOC || error == WSR_FRAME_ALLOC)
            s->failure.allocation_errno = errno;
    }
    return 0;
}
void wsr_close(struct wsr_stream *s) {
    if (!s)
        return;
    struct wsr_failure failure = s->failure;
    vs_screen_aead_clear(&s->codec);
    if (s->aes_active) {
        s->aes_api.final(&s->aes);
    }
    if (s->plain) {
        crypto_wipe(s->plain, s->wanted);
        free(s->plain);
    }
    free(s->body);
    free(s->config);
    memset(s, 0, sizeof(*s));
    s->failed = 1;
    s->failure = failure;
}
int wsr_init_crypto(struct wsr_stream *s, const struct cv_request *request, wsr_sink sink,
                    void *context) {
    if (!s) {
        return 0;
    }
    memset(s, 0, sizeof(*s));
    if (!sink || !request) {
        goto fail;
    }
    if (request->mode == CV_AES_CTR) {
        if (cp_aes_ctr_load(&s->aes_api) || s->aes_api.init(&s->aes, request->key, request->iv)) {
            goto fail;
        }
        s->aes_active = 1;
    } else if (request->mode != CV_CHACHA ||
               !vs_screen_aead_init(&s->codec, request->key, request->connection_id)) {
        goto fail;
    }
    s->sink = sink;
    s->context = context;
    return 1;
fail:
    reject(s, WSR_ARGUMENT);
    wsr_close(s);
    return 0;
}
int wsr_init(struct wsr_stream *s, const unsigned char shared[32], uint64_t id, wsr_sink sink,
             void *context) {
    struct cv_request request = {0};
    request.mode = CV_CHACHA;
    request.connection_id = id;
    if (shared) {
        memcpy(request.key, shared, sizeof(request.key));
    }
    int rc = wsr_init_crypto(s, shared ? &request : NULL, sink, context);
    crypto_wipe(&request, sizeof(request));
    return rc;
}
static int emit(struct wsr_stream *s, unsigned kind, const unsigned char *p, size_t n) {
    unsigned char h[CV_APV_HEADER_BYTES] = {0};
    unsigned i;
    if (!s->started) {
        if (!s->sink(s->context, (const unsigned char *)CV_APV_MAGIC, CV_APV_HEADER_BYTES))
            return 0;
        s->started = 1;
    }
    h[CV_APV_KIND_OFFSET] = (unsigned char)kind;
    for (i = 0; i < CV_APV_LENGTH_BYTES; i++)
        h[CV_APV_LENGTH_OFFSET + i] = (unsigned char)(n >> (i * 8));
    return s->sink(s->context, h, sizeof(h)) && s->sink(s->context, p, n);
}
int wsr_restart_decoder_output(struct wsr_stream *s) {
    if (!s->config || s->failed) {
        return 0;
    }
    /* The decoder has seen no bytes. Replay its header/config, but keep the
     * phone's current cipher, including any partially received video record. */
    s->started = s->idr_started = s->skipped = 0;
    return emit(s, CV_APV_CONFIG, s->config, s->config_n);
}
static int message(struct wsr_stream *s) {
    unsigned width, idr = 0;
    size_t n, at, k;
    /* Complete bounded body has already been consumed. This record neither
     * enters APV1 nor advances the video nonce/config/IDR state. */
    if (s->header[CV_FRAME_KIND_OFFSET] == CV_FRAME_KEEPALIVE ||
        s->header[CV_FRAME_KIND_OFFSET] == CV_FRAME_IGNORE ||
        s->header[CV_FRAME_KIND_OFFSET] == CV_FRAME_KEEPALIVE_WITH_BODY)
        return 1;
    if (s->header[CV_FRAME_KIND_OFFSET] == CV_FRAME_CONFIG) {
        if (!wsr_avcc(s->body, s->wanted, &width))
            return reject(s, WSR_CONFIG_FORMAT);
        if (s->expected_width &&
            !wsg_config(s->body, s->wanted, s->expected_width, s->expected_height))
            return reject(s, WSR_CONFIG_GEOMETRY);
        if (s->config) {
            if (s->config_n != s->wanted || memcmp(s->config, s->body, s->wanted))
                return reject(s, WSR_CONFIG_CHANGED);
            return 1;
        }
        s->config = malloc(s->wanted);
        if (!s->config)
            return reject(s, WSR_CONFIG_ALLOC);
        memcpy(s->config, s->body, s->wanted);
        s->config_n = s->wanted;
        s->width = width;
        return emit(s, CV_APV_CONFIG, s->body, s->wanted) || reject(s, WSR_DELIVERY);
    }
    if (!s->width)
        return reject(s, WSR_MISSING_CONFIG);
    s->plain = malloc(s->wanted);
    if (!s->plain)
        return reject(s, WSR_FRAME_ALLOC);
    if (s->aes_active) {
        n = s->wanted;
        if (s->aes_api.update(&s->aes, s->body, n, s->plain) ||
            !vs_screen_frame_validate(s->width, s->plain, n)) {
            return reject(s, WSR_FRAME_VALIDATION);
        }
    } else if (!vs_screen_aead_decrypt_frame(&s->codec, s->width, s->header, s->body, s->wanted,
                                             s->plain, s->wanted, &n)) {
        return reject(s, WSR_FRAME_VALIDATION);
    }
    /* Skipped frames still consume their cipher state. Never
     * reset crypto on a repeated config or while waiting for a random-access frame. */
    s->frames++;
    s->last_nal_mask = 0;
    for (at = 0; at < n;) {
        k = be(s->plain + at, s->width);
        at += s->width;
        unsigned type = s->plain[at] & CV_AVC_TYPE_MASK;
        s->last_nal_mask |= 1u << type;
        if (type == CV_AVC_IDR)
            idr = 1;
        at += k;
    }
    if (idr)
        s->idr_frames++;
    if (!s->idr_started) {
        if (!idr) {
            if (++s->skipped > WSR_MAX_PRE_IDR_FRAMES)
                return reject(s, WSR_IDR_LIMIT);
            return 1;
        }
        s->idr_started = 1;
    }
    return emit(s, CV_APV_VIDEO, s->plain, n) || reject(s, WSR_DELIVERY);
}
int wsr_feed(struct wsr_stream *s, const unsigned char *p, size_t n) {
    size_t take;
    if (!s || s->failed)
        return 0;
    if (!p && n) {
        reject(s, WSR_ARGUMENT);
        goto fail;
    }
    while (n) {
        if (s->header_n < CV_FRAME_HEADER_BYTES) {
            take = CV_FRAME_HEADER_BYTES - s->header_n;
            if (take > n)
                take = n;
            memcpy(s->header + s->header_n, p, take);
            s->header_n += take;
            p += take;
            n -= take;
            if (s->header_n < CV_FRAME_HEADER_BYTES)
                continue;
            s->wanted = le(s->header + CV_FRAME_SIZE_OFFSET);
            if (s->header[CV_FRAME_KIND_OFFSET] != CV_FRAME_VIDEO &&
                s->header[CV_FRAME_KIND_OFFSET] != CV_FRAME_CONFIG &&
                s->header[CV_FRAME_KIND_OFFSET] != CV_FRAME_KEEPALIVE &&
                s->header[CV_FRAME_KIND_OFFSET] != CV_FRAME_IGNORE &&
                s->header[CV_FRAME_KIND_OFFSET] != CV_FRAME_KEEPALIVE_WITH_BODY) {
                reject(s, WSR_HEADER_KIND);
                goto fail;
            }
            if ((!s->wanted && s->header[CV_FRAME_KIND_OFFSET] != CV_FRAME_KEEPALIVE &&
                 s->header[CV_FRAME_KIND_OFFSET] != CV_FRAME_IGNORE) ||
                s->wanted > WSR_LIMIT ||
                (s->header[CV_FRAME_KIND_OFFSET] == CV_FRAME_CONFIG &&
                 s->wanted > WSR_CONFIG_LIMIT)) {
                reject(s, WSR_HEADER_LENGTH);
                goto fail;
            }
            if (s->wanted) {
                s->body = malloc(s->wanted);
                if (!s->body) {
                    reject(s, WSR_BODY_ALLOC);
                    goto fail;
                }
            }
        }
        take = s->wanted - s->body_n;
        if (take > n)
            take = n;
        if (take)
            memcpy(s->body + s->body_n, p, take);
        s->body_n += take;
        p += take;
        n -= take;
        if (s->body_n < s->wanted)
            continue;
        if (!message(s))
            goto fail;
        s->messages++;
        if (s->plain) {
            crypto_wipe(s->plain, s->wanted);
            free(s->plain);
            s->plain = NULL;
        }
        free(s->body);
        s->body = NULL;
        s->wanted = s->body_n = s->header_n = 0;
    }
    return 1;
fail:
    wsr_close(s);
    return 0;
}
int wsr_finish(struct wsr_stream *s) {
    int ok = s && !s->failed && !s->header_n;
    if (s && !s->failed && s->header_n)
        reject(s, WSR_TRUNCATED_EOF);
    wsr_close(s);
    return ok;
}
