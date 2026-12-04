#ifndef SI_CANONICAL_IDENTITY_H
#define SI_CANONICAL_IDENTITY_H
#include "p5092_md5.h"
#include "records.h"

/* All callbacks use native string lifetimes. utf8_copy copies exact bytes into
 * caller-owned storage; it must reject truncation rather than normalize them.
 * assign_address assigns the prepared ASCII digest using the native string API.
 * resolve retains stock persisted flags/names/counter/eviction behavior. */
struct si_canonical_api {
    struct si_identity_queries queries;
    struct si_md5_api md5;
    int (*utf8_copy)(const void *native_string, unsigned char *bytes, size_t capacity,
                     size_t *size);
    void (*assign_address)(void *native_string, const char *address);
    uint32_t (*resolve)(void *proxy, struct si_native_payload *payload);
    void (*hash)(void *proxy, unsigned vendor, unsigned product, const void *serial, void *address);
    unsigned (*attached)(void *proxy, uint32_t id);
    struct si_native_record *(*find)(void *proxy, uint32_t id);
};
/* Per-call observations only. They never participate in identity/admission. */
struct si_identity_resolution {
    const char *reason;
    const struct si_native_payload *input;
    unsigned active, canonical, hash_called, hash_canonical;
    unsigned lookup_seen, native_attached_called, attached_result;
    uint32_t lookup_id;
};
struct si_canonical_identity {
    pthread_t event_thread;
    struct si_canonical_api api;
    void *proxy;
    struct si_native_payload *payload;
    unsigned char serial[SI_MD5_SERIAL_MAX_BYTES];
    size_t serial_size;
    char address[SI_MD5_ADDRESS_BYTES + 1];
    struct si_identity_resolution resolution;
};
/* Initialize on the SI event thread only after the complete fingerprint gate.
 * This scoped resolver is not a live detour or a deployment artifact. */
int si_canonical_init(struct si_canonical_identity *identity, const struct si_canonical_api *api);
/* wireless is a caller-verified session, not a wire-controlled authorization.
 * Non-CarPlay USB follows stock unchanged. Invalid canonical serial and nested
 * resolution fail before calling stock or modifying native/persisted records. */
int si_canonical_resolve(struct si_canonical_identity *identity, void *proxy,
                         struct si_native_payload *payload, unsigned wireless, uint32_t *id);
/* Caller proves id is the running WLAN owner. Exact serial and canonical
 * address match only; does not grant USB CarPlay eligibility or modify history. */
int si_canonical_usb_observation(struct si_canonical_identity *identity, void *proxy,
                                 struct si_native_payload *payload, uint32_t id);
/* Fixed diagnostic reasons only; no serial/address bytes are returned. */
int si_canonical_usb_serial_matches(struct si_canonical_identity *identity, void *proxy,
                                    const void *native_serial, uint32_t id, char *digest,
                                    const char **reason);
int si_canonical_usb_observation_diagnostic(struct si_canonical_identity *identity, void *proxy,
                                            struct si_native_payload *payload, uint32_t id,
                                            const char **reason);
/* Only the two reviewed call sites inside stock resolve route through these.
 * Unscoped, cross-thread and unrelated calls always retain stock behavior. */
void si_canonical_hash(struct si_canonical_identity *identity, void *proxy, unsigned vendor,
                       unsigned product, const void *serial, void *address);
unsigned si_canonical_attached(struct si_canonical_identity *identity, void *proxy, uint32_t id);
#endif
