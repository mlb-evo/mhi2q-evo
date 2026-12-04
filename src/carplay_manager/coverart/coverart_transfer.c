/* Adapted from luka-dev coverart_stream.c (2026 LuKa); see README.md. */
#include "coverart_transfer.h"
#include "coverart_image.h"
#include <stdlib.h>
#include <string.h>
static unsigned read_be16(const unsigned char *p) {
    return ((unsigned)p[0] << 8) | p[1];
}
static uint64_t read_be64(const unsigned char *p) {
    uint64_t n = 0;
    for (unsigned i = 0; i < IAP2_FILE_SIZE_BYTES; ++i) {
        n = (n << 8) | p[i];
    }
    return n;
}
static void file_clear(coverart_file_t *f) {
    free(f->data);
    memset(f, 0, sizeof(*f));
}
void coverart_transfer_reset(coverart_stream_t *s) {
    for (unsigned i = 0; i < IAP2_LINK_SESSION_COUNT; ++i) {
        file_clear(&s->files[i]);
    }
    memset(s, 0, sizeof(*s));
}
static int image_signature(const uint8_t *p, size_t len) {
    static const uint8_t png[] = {137, 80, 78, 71, 13, 10, 26, 10};
    return (len >= 3 && p[0] == COVERART_JPEG_PREFIX && p[1] == COVERART_JPEG_SOI &&
            p[2] == COVERART_JPEG_PREFIX) ||
           (len >= sizeof(png) && !memcmp(p, png, sizeof(png)));
}

static void make_file_room(coverart_stream_t *s) {
    unsigned i, count = 0, oldest = 0;
    uint32_t age = 0;
    for (i = 0; i < IAP2_LINK_SESSION_COUNT; ++i) {
        coverart_file_t *f = &s->files[i];
        if (!f->started) {
            continue;
        }
        ++count;
        if (s->order - f->order >= age) {
            age = s->order - f->order;
            oldest = i;
        }
    }
    if (count >= COVERART_STREAM_MAX_ACTIVE) {
        file_clear(&s->files[oldest]);
    }
}

enum coverart_transfer_result coverart_transfer_feed(coverart_stream_t *s, uint8_t session,
                                                     const uint8_t *p, size_t len, uint8_t **image,
                                                     size_t *image_len) {
    coverart_file_t *f;
    uint8_t op;
    size_t need, cap;
    uint8_t *data;
    *image = NULL;
    *image_len = 0;
    if (!p || len < IAP2_FILE_HEADER_BYTES) {
        return COVERART_FEED_SHORT_HEADER;
    }
    f = &s->files[p[IAP2_FILE_ID_OFFSET]];

    op = p[IAP2_FILE_OPCODE_OFFSET];
    p += IAP2_FILE_HEADER_BYTES;
    len -= IAP2_FILE_HEADER_BYTES;
    if (f->session != session) {
        file_clear(f);
    }
    f->session = session;
    if (op == IAP2_FILE_SETUP) { /* Setup: uint64 size, optionally uint16 type + metadata. */
        file_clear(f);
        f->session = session;
        f->kind = COVERART_TRANSFER_REJECTED; /* reject data after malformed/non-artwork Setup */
        unsigned type = len >= IAP2_FILE_SIZE_BYTES + IAP2_FILE_TYPE_BYTES
                            ? read_be16(p + IAP2_FILE_SIZE_BYTES)
                            : IAP2_FILE_ARTWORK;
        /* The live iPhone sends size-only Setup (8 bytes). Typed Setup is an
         * extension, not a prerequisite for an image transfer. Reject partial
         * size/type fields, and reject a known non-artwork type when present. */
        if (len < IAP2_FILE_SIZE_BYTES || len == IAP2_FILE_SIZE_BYTES + 1 ||
            type != IAP2_FILE_ARTWORK) {
            return COVERART_FEED_SETUP_TYPE;
        }
        f->expected = read_be64(p);
        if (f->expected > COVERART_STREAM_MAX_FILE) {
            return COVERART_FEED_SIZE_LIMIT;
        }
        f->kind = COVERART_TRANSFER_ACCEPTED;
        return COVERART_FEED_SETUP;
    }
    if (op == IAP2_FILE_CANCEL || op == IAP2_FILE_SUCCESS ||
        op == IAP2_FILE_FAILURE) { /* Cancel, success, failure */
        file_clear(f);
        return COVERART_FEED_STATUS;
    }
    if (op != IAP2_FILE_CONTINUE && op != IAP2_FILE_LAST && op != IAP2_FILE_FIRST &&
        op != IAP2_FILE_SINGLE) {
        return COVERART_FEED_UNKNOWN_OPCODE;
    }
    if (f->kind == COVERART_TRANSFER_REJECTED) {
        return COVERART_FEED_REJECTED_SETUP;
    }
    if (op & IAP2_FILE_FIRST) {
        free(f->data);
        f->data = NULL;
        f->len = f->cap = 0;
        f->started = 0;
        make_file_room(s);
        f->started = 1;
        f->order = ++s->order;
    } else if (!f->started) {
        return COVERART_FEED_NO_FIRST;
    }
    if (len > COVERART_STREAM_MAX_FILE - f->len || (f->expected && len > f->expected - f->len)) {
        file_clear(f);
        return COVERART_FEED_SIZE_OVERFLOW;
    }
    need = f->len + len;
    if (need > f->cap) {
        cap = f->cap ? f->cap : 4096u;
        while (cap < need) {
            cap = cap > COVERART_STREAM_MAX_FILE / 2u ? COVERART_STREAM_MAX_FILE : cap * 2u;
        }
        data = realloc(f->data, cap);
        if (!data) {
            file_clear(f);
            return COVERART_FEED_ALLOCATION;
        }
        f->data = data;
        f->cap = cap;
    }
    if (len) {
        memcpy(f->data + f->len, p, len);
    }
    f->len = need;
    /* Size-only Setup and transfers without Setup carry no type. Only accept
     * an image at offset zero; its signature may span data packets. */
    if (f->len >= 8 && !image_signature(f->data, f->len)) {
        file_clear(f);
        return COVERART_FEED_SIGNATURE;
    }
    if (op & IAP2_FILE_LAST) {
        if ((!f->expected || f->expected == f->len) && image_signature(f->data, f->len) &&
            (!s->have_image_order || (int32_t)(f->order - s->last_image_order) > 0)) {
            free(*image);
            *image = f->data;
            *image_len = f->len;
            f->data = NULL;
            s->last_image_order = f->order;
            s->have_image_order = 1;
        }
        file_clear(f);
        return *image ? COVERART_FEED_COMPLETE : COVERART_FEED_INCOMPLETE_OR_STALE;
    }
    return COVERART_FEED_PENDING;
}
