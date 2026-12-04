#ifndef PAIR_SRP_H
#define PAIR_SRP_H
#include <stddef.h>
/* Single attempt, RFC5054 3072-bit / SHA512 AirPlay pair-setup variant.
 * Caller obtains random48 from a CSPRNG. Zero initialize before start.
 * Private state is erased after verification (success or failure). */
struct pair_srp_session {
    unsigned char salt[16], secret[32], verifier[384], public_key[384];
    unsigned state;
};
int pair_srp_start(struct pair_srp_session *, const unsigned char random48[48]);
int pair_srp_verify(struct pair_srp_session *, const unsigned char a[384],
                    const unsigned char proof[64], unsigned char key[64],
                    unsigned char response[64]);
void pair_srp_clear(struct pair_srp_session *);
#endif
