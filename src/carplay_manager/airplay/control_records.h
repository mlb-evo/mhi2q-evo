#ifndef AIRPLAY_CONTROL_RECORDS_H
#define AIRPLAY_CONTROL_RECORDS_H
#include <stddef.h>
#include <stdint.h>
enum {
    AP_RECORD_KEY_BYTES = 32,
    AP_RECORD_NONCE_BYTES = 12,
    AP_RECORD_COUNTER_BYTES = 8,
    AP_RECORD_COUNTER_OFFSET = AP_RECORD_NONCE_BYTES - AP_RECORD_COUNTER_BYTES,
    AP_RECORD_LENGTH_BYTES = 2,
    AP_RECORD_TAG_BYTES = 16,
    AP_RECORD_OVERHEAD_BYTES = AP_RECORD_LENGTH_BYTES + AP_RECORD_TAG_BYTES,
    AP_RECORD_TX_MAX_BYTES = 16384,
    AP_RECORD_MAX_BYTES = 65535
};
struct ap_record_cipher {
    unsigned char read[AP_RECORD_KEY_BYTES], write[AP_RECORD_KEY_BYTES];
    uint64_t rx, tx;
    unsigned rx_end, tx_end, failed;
};
void ap_record_init(struct ap_record_cipher *, const unsigned char[AP_RECORD_KEY_BYTES],
                    const unsigned char[AP_RECORD_KEY_BYTES]);
/* Return 1 complete, 0 partial, -1 terminal error. One record per call.
 * Authenticated plaintext returned only after tag check. Caller owns queues. */
int ap_record_open(struct ap_record_cipher *, const unsigned char *, size_t, unsigned char *,
                   size_t, size_t *, size_t *);
int ap_record_seal(struct ap_record_cipher *, const unsigned char *, size_t, unsigned char *,
                   size_t, size_t *);
void ap_record_clear(struct ap_record_cipher *);
#endif
