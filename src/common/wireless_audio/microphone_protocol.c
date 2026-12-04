#include "microphone_protocol.h"
#include "../crypto/crypto_primitives.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <string.h>
void wam_clear(struct wam_packetizer *p) {
    if (p)
        crypto_wipe(p, sizeof(*p));
}
void wam_init(struct wam_packetizer *p, const unsigned char key[32], uint64_t format) {
    wam_clear(p);
    if (p && key && wam_rtp_rate(format)) {
        memcpy(p->key, key, sizeof(p->key));
        p->active = 1;
        p->rtp_samples = wam_rtp_rate(format) * WAM_FRAME_MS / WAM_MS_PER_SECOND;
    }
}
size_t wam_seal(struct wam_packetizer *p, const unsigned char *body, size_t n, unsigned char *wire,
                size_t capacity) {
    unsigned char nonce[CRYPTO_CHACHA20POLY1305_NONCE_BYTES] = {0};
    size_t bytes = WAM_WIRE_OVERHEAD + n;
    if (!p || !p->active || !body || !wire || !n || n > WAM_OPUS_MAX_BYTES || capacity < bytes ||
        p->nonce == UINT64_MAX)
        return 0;
    memset(wire, 0, WAC_RTP_HEADER_BYTES);
    wire[0] = WAC_RTP_FIXED_HEADER;
    wire[WAC_RTP_PAYLOAD_OFFSET] = WAM_PAYLOAD_TYPE;
    wire[WAC_RTP_SEQUENCE_OFFSET] = (unsigned char)(p->sequence >> 8);
    wire[WAC_RTP_SEQUENCE_OFFSET + 1] = (unsigned char)p->sequence;
    for (unsigned i = 0; i < sizeof(p->timestamp); ++i)
        wire[WAC_RTP_TIMESTAMP_OFFSET + i] = (unsigned char)(p->timestamp >> (24u - 8u * i));
    for (unsigned i = 0; i < WAC_WIRE_NONCE_BYTES; ++i)
        nonce[WAC_NONCE_PREFIX_BYTES + i] = (unsigned char)(p->nonce >> (8u * i));
    if (!crypto_chacha20poly1305_seal(p->key, nonce, wire + WAC_RTP_AAD_OFFSET, WAC_RTP_AAD_BYTES,
                                      body, n, wire + WAC_RTP_HEADER_BYTES))
        return 0;
    memcpy(wire + bytes - WAC_WIRE_NONCE_BYTES, nonce + WAC_NONCE_PREFIX_BYTES,
           WAC_WIRE_NONCE_BYTES);
    ++p->nonce;
    p->sequence = (p->sequence + 1u) & WAC_RTP_SEQUENCE_MASK;
    p->timestamp += p->rtp_samples;
    return bytes;
}

size_t wam_pcm_packet(struct wam_packetizer *p, const unsigned char *pcm, size_t n,
                      unsigned char *wire, size_t capacity) {
    if (!p || !pcm || !wire || n != WAM_PCM_FRAME_BYTES || capacity < WAM_PCM_WIRE_BYTES) {
        return 0;
    }
    memset(wire, 0, WAC_RTP_HEADER_BYTES);
    wire[0] = WAC_RTP_FIXED_HEADER;
    wire[WAC_RTP_PAYLOAD_OFFSET] = WAM_PCM_PAYLOAD_TYPE;
    wire[WAC_RTP_SEQUENCE_OFFSET] = (unsigned char)(p->sequence >> 8);
    wire[WAC_RTP_SEQUENCE_OFFSET + 1u] = (unsigned char)p->sequence;
    for (unsigned i = 0; i < sizeof(p->timestamp); ++i) {
        wire[WAC_RTP_TIMESTAMP_OFFSET + i] = (unsigned char)(p->timestamp >> (24u - 8u * i));
    }
    for (size_t i = 0; i < n; i += WAC_PCM_SAMPLE_BYTES) {
        wire[WAC_RTP_HEADER_BYTES + i] = pcm[i + 1u];
        wire[WAC_RTP_HEADER_BYTES + i + 1u] = pcm[i];
    }
    p->sequence = (p->sequence + 1u) & WAC_RTP_SEQUENCE_MASK;
    p->timestamp += WAM_PCM_FRAME_SAMPLES;
    return WAM_PCM_WIRE_BYTES;
}
