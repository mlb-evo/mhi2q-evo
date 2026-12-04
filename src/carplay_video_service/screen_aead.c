#include "screen_aead.h"
#include "../common/crypto/crypto_primitives.h"
#include "../common/iap2/iap2_tunnel_key.h"
#include "../../third_party/monocypher/monocypher.h"
#include <string.h>

void vs_screen_aead_clear(VSScreenAEAD *s) {
    if (s)
        crypto_wipe(s, sizeof(*s));
}
int vs_screen_aead_init(VSScreenAEAD *s, const unsigned char shared[32], uint64_t connection_id) {
    if (!s)
        return 0;
    vs_screen_aead_clear(s);
    if (!shared ||
        !iap2_tunnel_derive_read_key(shared, connection_id, crypto_hmac_sha512, NULL, s->key))
        return 0;
    s->active = 1;
    return 1;
}
int vs_screen_frame_validate(unsigned width, const unsigned char *p, size_t n) {
    size_t at = 0;
    if (!p || !n || (width != 1 && width != 2 && width != 4)) {
        return 0;
    }
    while (at < n) {
        uint32_t nal = 0;
        if (n - at < width) {
            return 0;
        }
        for (unsigned i = 0; i < width; i++) {
            nal = (nal << 8) | p[at++];
        }
        if (!nal || nal > n - at || (p[at] & CV_NAL_FORBIDDEN) || !(p[at] & CV_AVC_TYPE_MASK) ||
            (p[at] & CV_AVC_TYPE_MASK) > CV_AVC_SINGLE_NAL_MAX) {
            return 0;
        }
        at += nal;
    }
    return 1;
}
int vs_screen_aead_decrypt_frame(VSScreenAEAD *s, unsigned width,
                                 const unsigned char header[CV_FRAME_HEADER_BYTES],
                                 const unsigned char *sealed, size_t sealed_n,
                                 unsigned char *output, size_t capacity, size_t *output_n) {
    unsigned char nonce[CRYPTO_CHACHA20POLY1305_NONCE_BYTES] = {0};
    size_t n = 0;
    uint32_t wire_n;
    unsigned i;
    if (output_n)
        *output_n = 0;
    if (!s || !s->active || s->exhausted || !header || !sealed || !output || !output_n)
        goto fail;
    wire_n = (uint32_t)header[0] | (uint32_t)header[1] << 8 | (uint32_t)header[2] << 16 |
             (uint32_t)header[3] << 24;
    /* No cleartext fallback for short video frames. Config is a separate API. */
    if ((width != 1 && width != 2 && width != 4) || header[4] != CV_FRAME_VIDEO ||
        wire_n != sealed_n || sealed_n < CRYPTO_CHACHA20POLY1305_TAG_BYTES + 1 ||
        sealed_n - CRYPTO_CHACHA20POLY1305_TAG_BYTES > capacity)
        goto fail;
    n = sealed_n - CRYPTO_CHACHA20POLY1305_TAG_BYTES;
    for (i = 0; i < 8; i++)
        nonce[4 + i] = (unsigned char)(s->counter >> (i * 8));
    if (!crypto_chacha20poly1305_open(s->key, nonce, header, CV_FRAME_HEADER_BYTES, sealed,
                                      sealed_n, output))
        goto fail;
    if (!vs_screen_frame_validate(width, output, n)) {
        goto fail;
    }
    if (s->counter == UINT64_MAX)
        s->exhausted = 1;
    else
        s->counter++;
    *output_n = n;
    crypto_wipe(nonce, sizeof(nonce));
    return 1;
fail:
    if (output && n)
        crypto_wipe(output, n);
    crypto_wipe(nonce, sizeof(nonce));
    vs_screen_aead_clear(s);
    return 0;
}
