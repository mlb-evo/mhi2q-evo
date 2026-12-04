#include "control_records.h"
#include "../../common/crypto/crypto_primitives.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <string.h>
#include <limits.h>
static void nonce64(unsigned char nonce[AP_RECORD_NONCE_BYTES], uint64_t value) {
    unsigned i;
    memset(nonce, 0, AP_RECORD_NONCE_BYTES);
    for (i = 0; i < AP_RECORD_COUNTER_BYTES; i++) {
        nonce[AP_RECORD_COUNTER_OFFSET + i] = (unsigned char)value;
        value >>= CHAR_BIT;
    }
}
void ap_record_clear(struct ap_record_cipher *c) {
    crypto_wipe(c, sizeof(*c));
    c->failed = 1;
}
void ap_record_init(struct ap_record_cipher *c, const unsigned char r[AP_RECORD_KEY_BYTES],
                    const unsigned char w[AP_RECORD_KEY_BYTES]) {
    memset(c, 0, sizeof(*c));
    memcpy(c->read, r, AP_RECORD_KEY_BYTES);
    memcpy(c->write, w, AP_RECORD_KEY_BYTES);
}
int ap_record_open(struct ap_record_cipher *c, const unsigned char *in, size_t n,
                   unsigned char *out, size_t cap, size_t *used, size_t *plain) {
    unsigned char nonce[AP_RECORD_NONCE_BYTES];
    size_t length;
    *used = 0;
    *plain = 0;
    if (c->failed)
        return -1;
    if (n < AP_RECORD_LENGTH_BYTES)
        return 0;
    length = (size_t)in[0] | ((size_t)in[1] << CHAR_BIT);
    if (n < length + AP_RECORD_OVERHEAD_BYTES)
        return 0;
    if (c->rx_end || length > cap)
        goto bad;
    nonce64(nonce, c->rx);
    if (!crypto_chacha20poly1305_open(c->read, nonce, in, AP_RECORD_LENGTH_BYTES,
                                      in + AP_RECORD_LENGTH_BYTES, length + AP_RECORD_TAG_BYTES,
                                      out))
        goto bad;
    if (c->rx == UINT64_MAX)
        c->rx_end = 1;
    else
        c->rx++;
    *used = length + AP_RECORD_OVERHEAD_BYTES;
    *plain = length;
    return 1;
bad:
    ap_record_clear(c);
    return -1;
}
int ap_record_seal(struct ap_record_cipher *c, const unsigned char *in, size_t n,
                   unsigned char *out, size_t cap, size_t *used) {
    unsigned char nonce[AP_RECORD_NONCE_BYTES];
    *used = 0;
    if (c->failed || c->tx_end || n > AP_RECORD_TX_MAX_BYTES ||
        n + AP_RECORD_OVERHEAD_BYTES > cap) {
        ap_record_clear(c);
        return 0;
    }
    out[0] = (unsigned char)n;
    out[1] = (unsigned char)(n >> CHAR_BIT);
    nonce64(nonce, c->tx);
    if (!crypto_chacha20poly1305_seal(c->write, nonce, out, AP_RECORD_LENGTH_BYTES, in, n,
                                      out + AP_RECORD_LENGTH_BYTES)) {
        ap_record_clear(c);
        return 0;
    }
    if (c->tx == UINT64_MAX)
        c->tx_end = 1;
    else
        c->tx++;
    *used = n + AP_RECORD_OVERHEAD_BYTES;
    return 1;
}
