#include "buffered_audio.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <limits.h>
#include <string.h>
uint64_t bap_be(const unsigned char *p, unsigned n) {
    uint64_t v = 0;
    while (n--) {
        v = (v << 8) | *p++;
    }
    return v;
}
int bap_samples(int64_t v, uint32_t scale, int64_t *out) {
    int64_t whole, tail;
    if (!scale || scale > INT32_MAX) {
        return 0;
    }
    whole = v / scale;
    tail = v % scale * WAC_MEDIA_RATE / scale;
    if (whole > INT64_MAX / WAC_MEDIA_RATE || whole < INT64_MIN / WAC_MEDIA_RATE) {
        return 0;
    }
    whole *= WAC_MEDIA_RATE;
    if ((tail > 0 && whole > INT64_MAX - tail) || (tail < 0 && whole < INT64_MIN - tail)) {
        return 0;
    }
    *out = whole + tail;
    return 1;
}
static int leb(const unsigned char *p, size_t n, size_t *at, uint64_t *out) {
    uint64_t v = 0;
    for (unsigned shift = 0; shift < BAP_UINT_BITS; shift += BAP_ULEB_PAYLOAD_BITS) {
        unsigned b;
        if (*at == n) {
            return 0;
        }
        b = p[(*at)++];
        if (shift == BAP_UINT_TOP_SHIFT && (b & BAP_ULEB_FINAL_FORBIDDEN_MASK)) {
            return 0;
        }
        v |= (uint64_t)(b & BAP_ULEB_PAYLOAD_MASK) << shift;
        if (!(b & BAP_ULEB_MORE_MASK)) {
            *out = v;
            return 1;
        }
    }
    return 0;
}
static int trim(const unsigned char *p, size_t n, unsigned *out) {
    int64_t samples;
    if (n != BAP_TIME_BYTES + BAP_SCALE_BYTES ||
        !bap_samples((int64_t)bap_be(p, BAP_TIME_BYTES),
                     (uint32_t)bap_be(p + BAP_TIME_BYTES, BAP_SCALE_BYTES), &samples)) {
        return 0;
    }
    *out = samples < 0                       ? 0
           : samples > WAC_AAC_FRAME_SAMPLES ? WAC_AAC_FRAME_SAMPLES
                                             : (unsigned)samples;
    return 1;
}
int bap_open(const unsigned char key[32], const unsigned char *p, size_t n, unsigned char *plain,
             struct bap_packet *packet) {
    size_t bytes, at = 0;
    int extension = -1;
    if (!key || !p || !plain || !packet) {
        return 0;
    }
    memset(packet, 0, sizeof(*packet));
    if (n < BAP_OVERHEAD || n > BAP_RECORD_BYTES) {
        return 0;
    }
    bytes = n - BAP_OVERHEAD;
    for (unsigned variant = 0; variant < 2; ++variant) {
        crypto_aead_ctx cipher;
        crypto_aead_init_djb(&cipher, key, p + n - BAP_NONCE_BYTES);
        int rc = crypto_aead_read(
            &cipher, plain, p + BAP_HEADER_BYTES + bytes, variant ? p : p + BAP_AUDIO_AAD_OFFSET,
            variant ? BAP_EXTENSION_AAD_BYTES : BAP_AUDIO_AAD_BYTES, p + BAP_HEADER_BYTES, bytes);
        crypto_wipe(&cipher, sizeof(cipher));
        if (!rc) {
            extension = (int)variant;
            break;
        }
    }
    if (extension < 0) {
        crypto_wipe(plain, bytes);
        return 0;
    }
    if (!bap_samples((int64_t)bap_be(p, BAP_TIME_BYTES),
                     (uint32_t)bap_be(p + BAP_TIME_BYTES, BAP_SCALE_BYTES), &packet->sample)) {
        return 0;
    }
    packet->sequence = (uint32_t)bap_be(p + BAP_TIME_BYTES + BAP_SCALE_BYTES, BAP_SEQUENCE_BYTES);
    if (extension) {
        uint64_t seen = 0;
        for (;;) {
            uint64_t tag, len;
            if (!leb(plain, bytes, &at, &tag)) {
                return 0;
            }
            if (tag == BAP_TLV_END) {
                break;
            }
            if (!leb(plain, bytes, &at, &len) || len > bytes - at) {
                return 0;
            }
            if (tag < BAP_UINT_BITS) {
                if (seen & (UINT64_C(1) << tag)) {
                    return 0;
                }
                seen |= UINT64_C(1) << tag;
            }
            const unsigned char *v = plain + at;
            if (tag == BAP_TLV_FORMAT || tag == BAP_TLV_SPF || tag == BAP_TLV_COOKIE_ID) {
                if (!len || len > sizeof(uint64_t)) {
                    return 0;
                }
                uint64_t value = bap_be(v, (unsigned)len);
                if (tag == BAP_TLV_FORMAT && value != BAP_AAC_INDEX) {
                    return 0;
                }
                if (tag == BAP_TLV_SPF && value != WAC_AAC_FRAME_SAMPLES) {
                    return 0;
                }
                if (tag == BAP_TLV_COOKIE_ID) {
                    packet->cookie_id = value;
                    packet->cookie_id_present = 1;
                }
            } else if (tag == BAP_TLV_COOKIE) {
                if (!len || len > BAP_COOKIE_BYTES || !bap_aac_cookie(v, (size_t)len)) {
                    return 0;
                }
                packet->cookie = v;
                packet->cookie_bytes = (size_t)len;
            } else if (tag == BAP_TLV_TRIM_START || tag == BAP_TLV_TRIM_END) {
                if (!trim(v, (size_t)len,
                          tag == BAP_TLV_TRIM_START ? &packet->trim_start : &packet->trim_end)) {
                    return 0;
                }
            } else if ((tag == BAP_TLV_LOUDNESS && len != BAP_LOUDNESS_BYTES) ||
                       (tag == BAP_TLV_MEDIA_KIND && len != BAP_MEDIA_KIND_BYTES) ||
                       (tag == BAP_TLV_SOUNDCHECK && len % BAP_SOUNDCHECK_RECORD_BYTES)) {
                return 0;
            }
            at += (size_t)len;
        }
    }
    packet->unit = plain + at;
    packet->unit_bytes = bytes - at;
    return packet->unit_bytes <= WAC_AAC_MAX_UNIT_BYTES;
}
/* Legacy buffered RTP, as implemented by Shairport Sync's buffered processor.
 * AAD covers timestamp/SSRC; the trailing 64-bit nonce is zero-prefixed for IETF. */
int bap_rtp_open(const unsigned char key[32], const unsigned char *p, size_t n,
                 unsigned char *plain, struct bap_packet *packet) {
    unsigned char nonce[BAP_RTP_IETF_NONCE_BYTES] = {0};
    if (!key || !p || !plain || !packet || n < BAP_RTP_OVERHEAD || n > BAP_RECORD_BYTES) {
        return 0;
    }
    memset(packet, 0, sizeof(*packet));
    size_t bytes = n - BAP_RTP_OVERHEAD;
    memcpy(nonce + sizeof(nonce) - BAP_NONCE_BYTES, p + n - BAP_NONCE_BYTES, BAP_NONCE_BYTES);
    crypto_aead_ctx cipher;
    crypto_aead_init_ietf(&cipher, key, nonce);
    int rc = crypto_aead_read(&cipher, plain, p + BAP_RTP_HEADER_BYTES + bytes,
                              p + BAP_RTP_TIMESTAMP_OFFSET, BAP_RTP_AAD_BYTES,
                              p + BAP_RTP_HEADER_BYTES, bytes);
    crypto_wipe(&cipher, sizeof(cipher));
    /* An authenticated empty record is valid: the phone opens each new track
     * with one at the anchor timestamp (2026-12-03 WLAN car log). */
    if (rc || bytes > WAC_AAC_MAX_UNIT_BYTES) {
        crypto_wipe(plain, bytes);
        return 0;
    }
    packet->sample = (int64_t)bap_be(p + BAP_RTP_TIMESTAMP_OFFSET, sizeof(uint32_t));
    packet->sequence = (uint32_t)bap_be(p, sizeof(uint32_t)) & BAP_RTP_SEQUENCE_MASK;
    packet->unit = plain;
    packet->unit_bytes = bytes;
    return 1;
}
static int descriptors(const unsigned char *p, size_t n, unsigned depth, unsigned *found) {
    size_t at = 0;
    if (depth > BAP_DESCRIPTOR_MAX_DEPTH) {
        return 0;
    }
    while (at < n) {
        unsigned tag = p[at++], len = 0, done = 0;
        for (unsigned i = 0; i < BAP_DESCRIPTOR_LENGTH_BYTES; ++i) {
            if (at == n) {
                return 0;
            }
            unsigned b = p[at++];
            len = (len << BAP_ULEB_PAYLOAD_BITS) | (b & BAP_ULEB_PAYLOAD_MASK);
            if (!(b & BAP_ULEB_MORE_MASK)) {
                done = 1;
                break;
            }
        }
        if (!done || len > n - at) {
            return 0;
        }
        const unsigned char *v = p + at;
        unsigned skip;
        if (tag == BAP_ES_DESCRIPTOR) {
            if (len < BAP_ES_HEADER_BYTES ||
                (v[BAP_ES_FLAGS_OFFSET] &
                 (BAP_ES_DEPENDENCY_FLAG | BAP_ES_URL_FLAG | BAP_ES_OCR_FLAG))) {
                return 0;
            }
            skip = BAP_ES_HEADER_BYTES;
        } else if (tag == BAP_DECODER_DESCRIPTOR) {
            if (len < BAP_DECODER_HEADER_BYTES || v[0] != BAP_MPEG4_AUDIO) {
                return 0;
            }
            skip = BAP_DECODER_HEADER_BYTES;
        } else if (tag == BAP_ASC_DESCRIPTOR) {
            if (len != WAC_AAC_ASC_BYTES || v[0] != WAC_AAC_ASC_PREFIX ||
                v[1] != WAC_AAC_ASC_SUFFIX || (*found)++) {
                return 0;
            }
            at += len;
            continue;
        } else if (tag == BAP_SL_DESCRIPTOR) {
            at += len;
            continue;
        } else {
            return 0;
        }
        if (!descriptors(v + skip, len - skip, depth + 1, found)) {
            return 0;
        }
        at += len;
    }
    return 1;
}
int bap_aac_cookie(const unsigned char *p, size_t n) {
    unsigned found = 0;
    return p && n && n <= BAP_COOKIE_BYTES && descriptors(p, n, 0, &found) && found == 1;
}
