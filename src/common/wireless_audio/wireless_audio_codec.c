#include "wireless_audio_codec.h"
#include "../crypto/crypto_primitives.h"
#include "../iap2/iap2_tunnel_key.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <string.h>

#define WAC_PACKET_OVERHEAD                                                                        \
    (WAC_RTP_HEADER_BYTES + CRYPTO_CHACHA20POLY1305_TAG_BYTES + WAC_WIRE_NONCE_BYTES)
int wac_wire_format(uint64_t bits, struct wac_wire_format *f) {
    struct wac_format pcm;
    if (!f)
        return 0;
    memset(f, 0, sizeof(*f));
    if (bits == WAC_FORMAT_OPUS_16000_MONO || bits == WAC_FORMAT_OPUS_24000_MONO ||
        bits == WAC_FORMAT_OPUS_48000_MONO) {
        f->encoding = WAC_OPUS;
        f->rate = bits == WAC_FORMAT_OPUS_16000_MONO   ? WAC_OPUS_RATE_16000
                  : bits == WAC_FORMAT_OPUS_24000_MONO ? WAC_OPUS_RATE_24000
                                                       : WAC_MEDIA_RATE;
        f->channels = WAC_VOICE_CHANNELS;
        return 1;
    }
    if (bits == WAC_FORMAT_REFERENCE_AAC_LC_48000) {
        f->encoding = WAC_AAC_LC;
        f->rate = WAC_MEDIA_RATE;
        f->channels = WAC_MEDIA_CHANNELS;
        return 1;
    }
    if (!wac_format(bits, &pcm))
        return 0;
    f->encoding = WAC_LPCM;
    f->rate = pcm.rate;
    f->channels = pcm.channels;
    return 1;
}
int wac_format(uint64_t bits, struct wac_format *f) {
    if (!f)
        return 0;
    memset(f, 0, sizeof(*f));
    /* Only formats already present in our /info output masks. */
    if (bits == WAC_FORMAT_PCM_S16_16000_MONO) {
        f->rate = WAC_VOICE_RATE;
        f->channels = WAC_VOICE_CHANNELS;
    } else if (bits == WAC_FORMAT_PCM_S16_48000_STEREO) {
        f->rate = WAC_MEDIA_RATE;
        f->channels = WAC_MEDIA_CHANNELS;
    } else
        return 0;
    f->bits = WAC_PCM_BITS;
    return 1;
}
void wac_clear(struct wac_stream *s) {
    if (s)
        crypto_wipe(s, sizeof(*s));
}
int wac_init_key(struct wac_stream *s, const unsigned char key[32], uint64_t bits) {
    if (!s)
        return 0;
    wac_clear(s);
    if (!key || !wac_wire_format(bits, &s->wire_format)) {
        wac_clear(s);
        return 0;
    }
    memcpy(s->key, key, sizeof(s->key));
    s->format.rate = s->wire_format.rate;
    s->format.channels = s->wire_format.channels;
    s->format.bits = s->wire_format.encoding == WAC_LPCM ? WAC_PCM_BITS : 0;
    s->active = 1;
    return 1;
}
int wac_init(struct wac_stream *s, const unsigned char shared[32], uint64_t id, uint64_t bits) {
    unsigned char key[32] = {0};
    int rc;
    if (!shared || !iap2_tunnel_derive_read_key(shared, id, crypto_hmac_sha512, NULL, key)) {
        wac_clear(s);
        crypto_wipe(key, sizeof(key));
        return 0;
    }
    rc = wac_init_key(s, key, bits);
    crypto_wipe(key, sizeof(key));
    return rc;
}
static uint32_t wac_be(const unsigned char *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
enum wac_result wac_pcm_open(uint64_t format, const unsigned char *wire, size_t n,
                             unsigned char *out, size_t cap, struct wac_packet *packet) {
    struct wac_format pcm;
    size_t bytes;
    if (packet) {
        memset(packet, 0, sizeof(*packet));
    }
    if (!wire || !out || !packet || !wac_format(format, &pcm)) {
        return WAC_ARGUMENT;
    }
    if (n <= WAC_RTP_HEADER_BYTES || n > WAC_MAX_DATAGRAM || wire[0] != WAC_RTP_FIXED_HEADER) {
        return WAC_PACKET;
    }
    bytes = n - WAC_RTP_HEADER_BYTES;
    if (bytes % (pcm.channels * WAC_PCM_SAMPLE_BYTES)) {
        return WAC_ALIGNMENT;
    }
    if (bytes > cap ||
        ((uintptr_t)out >= (uintptr_t)wire ? (uintptr_t)out - (uintptr_t)wire < n
                                           : (uintptr_t)wire - (uintptr_t)out < bytes)) {
        return WAC_ARGUMENT;
    }
    for (size_t i = 0; i < bytes; i += WAC_PCM_SAMPLE_BYTES) {
        out[i] = wire[WAC_RTP_HEADER_BYTES + i + 1u];
        out[i + 1u] = wire[WAC_RTP_HEADER_BYTES + i];
    }
    packet->bytes = bytes;
    packet->samples = bytes / (pcm.channels * WAC_PCM_SAMPLE_BYTES);
    packet->sequence =
        (unsigned)wire[WAC_RTP_SEQUENCE_OFFSET] << 8 | wire[WAC_RTP_SEQUENCE_OFFSET + 1u];
    packet->timestamp = wac_be(wire + WAC_RTP_TIMESTAMP_OFFSET);
    packet->ssrc = wac_be(wire + WAC_RTP_SSRC_OFFSET);
    packet->payload_type = wire[WAC_RTP_PAYLOAD_OFFSET] & WAC_RTP_PAYLOAD_MASK;
    return WAC_OK;
}
enum wac_result wac_open(struct wac_stream *s, const unsigned char *wire, size_t n,
                         unsigned char *out, size_t cap, struct wac_packet *result) {
    unsigned char nonce[CRYPTO_CHACHA20POLY1305_NONCE_BYTES] = {0};
    uint64_t number = 0, delta = 0;
    size_t bytes;
    unsigned i;
    uint32_t ssrc;
    enum wac_result error = WAC_OK;
    if (result)
        memset(result, 0, sizeof(*result));
    if (!s || !s->active || !wire || !out || !result)
        return WAC_ARGUMENT;
    if (n < WAC_PACKET_OVERHEAD + 1 || n > WAC_MAX_DATAGRAM || wire[0] != WAC_RTP_FIXED_HEADER)
        return WAC_PACKET;
    bytes = n - WAC_PACKET_OVERHEAD;
    if (bytes > cap)
        return WAC_ARGUMENT;
    if ((uintptr_t)out >= (uintptr_t)wire ? (uintptr_t)out - (uintptr_t)wire < n
                                          : (uintptr_t)wire - (uintptr_t)out < bytes)
        return WAC_ARGUMENT;
    memcpy(nonce + WAC_NONCE_PREFIX_BYTES, wire + n - WAC_WIRE_NONCE_BYTES, WAC_WIRE_NONCE_BYTES);
    for (i = 0; i < WAC_WIRE_NONCE_BYTES; i++)
        number |= (uint64_t)nonce[WAC_NONCE_PREFIX_BYTES + i] << (i * 8);
    if (!crypto_chacha20poly1305_open(s->key, nonce, wire + WAC_RTP_AAD_OFFSET, WAC_RTP_AAD_BYTES,
                                      wire + WAC_RTP_HEADER_BYTES,
                                      bytes + CRYPTO_CHACHA20POLY1305_TAG_BYTES, out))
        error = WAC_AUTH;
    crypto_wipe(nonce, sizeof(nonce));
    if (error != WAC_OK)
        goto fail;
    ssrc = wac_be(wire + WAC_RTP_SSRC_OFFSET);
    if (s->started && ssrc != s->ssrc) {
        error = WAC_SOURCE;
        goto fail;
    }
    if (s->wire_format.encoding == WAC_LPCM &&
        bytes % (WAC_PCM_SAMPLE_BYTES * s->format.channels)) {
        error = WAC_ALIGNMENT;
        goto fail;
    }
    if (s->wire_format.encoding == WAC_AAC_LC && bytes > WAC_AAC_MAX_UNIT_BYTES) {
        error = WAC_PACKET;
        goto fail;
    }
    if (s->wire_format.encoding == WAC_OPUS && bytes > WAC_OPUS_MAX_UNIT_BYTES) {
        error = WAC_PACKET;
        goto fail;
    }
    if (s->started && number <= s->highest) {
        delta = s->highest - number;
        if (delta >= WAC_REPLAY_WINDOW_BITS || (s->seen & ((uint64_t)1 << delta))) {
            error = WAC_REPLAY;
            goto fail;
        }
    }
    if (!s->started) {
        s->highest = number;
        s->seen = 1;
        s->ssrc = ssrc;
        s->started = 1;
    } else if (number > s->highest) {
        delta = number - s->highest;
        s->seen = delta >= WAC_REPLAY_WINDOW_BITS ? 1 : (s->seen << delta) | 1;
        s->highest = number;
    } else
        s->seen |= (uint64_t)1 << delta;
    result->nonce = number;
    result->timestamp = wac_be(wire + WAC_RTP_TIMESTAMP_OFFSET);
    result->ssrc = ssrc;
    result->sequence =
        (unsigned)wire[WAC_RTP_SEQUENCE_OFFSET] << 8 | wire[WAC_RTP_SEQUENCE_OFFSET + 1];
    result->payload_type = wire[WAC_RTP_PAYLOAD_OFFSET] & WAC_RTP_PAYLOAD_MASK;
    result->bytes = bytes;
    result->samples = s->wire_format.encoding == WAC_LPCM
                          ? bytes / (WAC_PCM_SAMPLE_BYTES * s->format.channels)
                          : 0;
    return WAC_OK;
fail:
    crypto_wipe(out, bytes);
    return error;
}
