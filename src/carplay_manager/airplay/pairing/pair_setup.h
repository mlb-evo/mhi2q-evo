#ifndef PAIR_SETUP_H
#define PAIR_SETUP_H
#include "pair_srp.h"
#include "pair_tlv8.h"
#define PAIR_SETUP_ID_MAX 128u
#define PAIR_SETUP_RANDOM_BYTES 48u
/* Accessory identity is provided by persistent store. Completed peer is ONLY
 * eligible for persistence after successful return with state=6. */
struct pair_setup_session {
    struct pair_srp_session srp;
    unsigned char key[64], peer_id[PAIR_SETUP_ID_MAX], peer_key[32];
    size_t peer_id_n;
    unsigned state;
};
int pair_setup_handle(struct pair_setup_session *, const unsigned char *, size_t,
                      const unsigned char random48[PAIR_SETUP_RANDOM_BYTES],
                      const unsigned char identity_sk[64], const unsigned char *identity,
                      size_t identity_n, unsigned char out[PAIR_TLV8_MAX], size_t *out_n);
void pair_setup_clear(struct pair_setup_session *);
#endif
