#ifndef SI_P5092_MD5_H
#define SI_P5092_MD5_H
#include <stddef.h>
#include <stdint.h>

enum {
    /* Exact serial bytes hashed for both USB and BT bootstrap identities. */
    SI_MD5_SERIAL_MAX_BYTES = 255,
    SI_MD5_ENGINE_WORDS = 26,
    SI_MD5_DIGEST_BYTES = 16,
    SI_MD5_HEX_PER_BYTE = 2,
    SI_MD5_ADDRESS_BYTES = SI_MD5_DIGEST_BYTES * SI_MD5_HEX_PER_BYTE
};
/* libutil IPL vector ABI, verified by saved-code execution. */
struct si_md5_digest {
    unsigned size;
    unsigned char *data;
    unsigned capacity;
};
struct si_md5_api {
    void (*construct)(void *);
    void (*destroy)(void *);
    void (*update)(void *, const void *, unsigned);
    const struct si_md5_digest *(*digest)(void *);
};
/* Exact serial bytes only. Empty/NUL-containing/oversized inputs fail without
 * changing address; VID/PID, trimming and Unicode normalization are absent. */
int si_md5_address(const struct si_md5_api *api, const unsigned char *serial, size_t size,
                   char address[SI_MD5_ADDRESS_BYTES + 1]);
#endif
