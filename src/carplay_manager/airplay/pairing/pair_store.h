#ifndef PAIR_STORE_H
#define PAIR_STORE_H
#include <stddef.h>
/* Existing WCPID1 persistent record; UUID text followed by an Ed25519 seed. */
#define PAIR_STORE_IDENTITY_MAGIC "WCPID1\0\0"
enum {
    PAIR_STORE_MAGIC_BYTES = 8,
    PAIR_STORE_UUID_BYTES = 16,
    PAIR_STORE_UUID_TEXT_BYTES = 36,
    PAIR_STORE_SEED_BYTES = 32,
    PAIR_STORE_PUBLIC_KEY_BYTES = 32,
    PAIR_STORE_SECRET_KEY_BYTES = 64,
    PAIR_STORE_IDENTITY_BYTES =
        PAIR_STORE_MAGIC_BYTES + PAIR_STORE_UUID_TEXT_BYTES + PAIR_STORE_SEED_BYTES,
    PAIR_STORE_UUID_DASH1_BYTE = 4,
    PAIR_STORE_UUID_DASH2_BYTE = 6,
    PAIR_STORE_UUID_DASH3_BYTE = 8,
    PAIR_STORE_UUID_DASH4_BYTE = 10,
    PAIR_STORE_UUID_DASH1_TEXT = 2 * PAIR_STORE_UUID_DASH1_BYTE,
    PAIR_STORE_UUID_DASH2_TEXT = 2 * PAIR_STORE_UUID_DASH2_BYTE + 1,
    PAIR_STORE_UUID_DASH3_TEXT = 2 * PAIR_STORE_UUID_DASH3_BYTE + 2,
    PAIR_STORE_UUID_DASH4_TEXT = 2 * PAIR_STORE_UUID_DASH4_BYTE + 3,
    PAIR_STORE_UUID_VERSION_OFFSET = 6,
    PAIR_STORE_UUID_VARIANT_OFFSET = 8,
    PAIR_STORE_UUID_VERSION_MASK = 0x0f,
    PAIR_STORE_UUID_VERSION_RANDOM = 0x40,
    PAIR_STORE_UUID_VARIANT_MASK = 0x3f,
    PAIR_STORE_UUID_VARIANT_RFC4122 = 0x80
};
struct pair_store_identity {
    char id[PAIR_STORE_UUID_TEXT_BYTES + 1];
    unsigned char sk[PAIR_STORE_SECRET_KEY_BYTES], pk[PAIR_STORE_PUBLIC_KEY_BYTES];
};
struct pair_store_peer {
    unsigned char id[128], pk[32];
    size_t id_n;
    unsigned present;
};
int pair_store_identity_load(const char *, struct pair_store_identity *);
/* Caller holds receiver-instance lock. Preserve existing identity; create only
 * when both identity and peer stores are absent. Never replace invalid state. */
int pair_store_identity_load_or_create(const char *path, const char *peer_path,
                                       struct pair_store_identity *, const char **operation);
int pair_store_peer_load(const char *, const struct pair_store_identity *,
                         struct pair_store_peer *);
int pair_store_peer_save(const char *, const char *token, const struct pair_store_identity *,
                         const struct pair_store_peer *);
/* Bounded regular-file read. No symlink, no inherited descriptor. */
int pair_store_read_file(const char *, unsigned char *, size_t, size_t *);
int pair_store_random_bytes(unsigned char *, size_t);
#endif
