#include "../src/hook_smartphone_integrator/canonical_identity.h"
#include <assert.h>
#include <string.h>

static struct si_canonical_identity identity;
static struct si_native_record row;
static unsigned block, allow = 1, present = 1, legacy_hash, legacy_attached, resolves, assigned;
static unsigned try_nested, try_cross_thread, unrelated_hash;
static const unsigned char exact_serial[] = "A-bC012";
static const char canonical[] = "7bbd5e395f6b8f44bfa4b7178061fd53";
static unsigned char golden[SI_MD5_DIGEST_BYTES] = {0x7b, 0xbd, 0x5e, 0x39, 0x5f, 0x6b, 0x8f, 0x44,
                                                    0xbf, 0xa4, 0xb7, 0x17, 0x80, 0x61, 0xfd, 0x53};
static struct si_md5_digest digest = {SI_MD5_DIGEST_BYTES, golden, SI_MD5_DIGEST_BYTES};
static unsigned blacklisted(void *proxy, unsigned method, unsigned vendor, unsigned product) {
    assert(proxy == &row && method == SI_NATIVE_METHOD_CARPLAY);
    assert(vendor == SI_NATIVE_VENDOR_APPLE && product == 0x1234);
    return block;
}
static unsigned allowed(void *proxy, unsigned method, unsigned apple) {
    assert(proxy == &row && method == SI_NATIVE_METHOD_CARPLAY && apple);
    return allow;
}
static void construct(void *engine) {
    memset(engine, 0, SI_MD5_ENGINE_WORDS * sizeof(uint32_t));
}
static void destroy(void *engine) {
    (void)engine;
}
static void update(void *engine, const void *bytes, unsigned size) {
    (void)engine;
    assert(size == sizeof(exact_serial) - 1 && !memcmp(bytes, exact_serial, size));
}
static const struct si_md5_digest *get_digest(void *engine) {
    (void)engine;
    return &digest;
}
/* Plain bytes are only test string fixtures, never native Unicode objects. */
static int copy_bytes(const void *string, unsigned char *bytes, size_t capacity, size_t *size) {
    size_t length = strlen(string);
    if (length > capacity)
        return 0;
    memcpy(bytes, string, length);
    *size = length;
    return 1;
}
static void assign(void *string, const char *address) {
    assert(!strcmp(address, canonical));
    strcpy(string, address);
    assigned++;
}
static void hash(void *proxy, unsigned vendor, unsigned product, const void *serial,
                 void *address) {
    (void)proxy;
    (void)vendor;
    (void)product;
    (void)serial;
    strcpy(address, "legacy");
    legacy_hash++;
}
static unsigned attached(void *proxy, uint32_t id) {
    assert(proxy == &row && id == row.id);
    legacy_attached++;
    return 1;
}
static struct si_native_record *find(void *proxy, uint32_t id) {
    assert(proxy == &row && id == row.id);
    return present ? &row : NULL;
}
static void *cross_thread(void *payload) {
    struct si_native_payload *p = payload;
    unsigned char output[SI_NATIVE_STRING_BYTES];
    uint32_t id = 0xdeadbeef;
    assert(!si_canonical_usb_observation(&identity, &row, p, row.id));
    assert(!si_canonical_resolve(&identity, &row, p, 0, &id) && id == 0xdeadbeef);
    si_canonical_hash(&identity, &row, p->vendor, p->product, p->serial, output);
    assert(!strcmp((char *)output, "legacy"));
    assert(si_canonical_attached(&identity, &row, row.id) == 1);
    return NULL;
}
static uint32_t resolve(void *proxy, struct si_native_payload *payload) {
    uint32_t untouched = 0xdeadbeef;
    pthread_t worker;
    resolves++;
    if (try_nested)
        assert(!si_canonical_resolve(&identity, proxy, payload, 0, &untouched) &&
               untouched == 0xdeadbeef);
    if (try_cross_thread) {
        assert(!pthread_create(&worker, NULL, cross_thread, payload));
        assert(!pthread_join(worker, NULL));
    }
    if (unrelated_hash) {
        unsigned char output[SI_NATIVE_STRING_BYTES];
        si_canonical_hash(&identity, proxy, payload->vendor, payload->product, row.payload.serial,
                          output);
        assert(!strcmp((char *)output, "legacy"));
    }
    si_canonical_hash(&identity, proxy, payload->vendor, payload->product, payload->serial,
                      payload->address);
    /* Stock collision handling suffixes attached IDs. Tests distinguish reuse. */
    return si_canonical_attached(&identity, proxy, row.id) ? row.id + 1 : row.id;
}
static void reset(struct si_native_payload *payload) {
    memset(payload, 0, sizeof(*payload));
    payload->vendor = SI_NATIVE_VENDOR_APPLE;
    payload->product = 0x1234;
    payload->connection = SI_NATIVE_CONNECTION_USB;
    strcpy((char *)payload->serial, (const char *)exact_serial);
    memset(&row, 0, sizeof(row));
    row.id = 100;
    row.payload.connection = SI_NATIVE_CONNECTION_WLAN;
    row.payload.method = SI_NATIVE_METHOD_CARPLAY;
    strcpy((char *)row.payload.serial, (const char *)exact_serial);
    strcpy((char *)row.payload.address, canonical);
    legacy_hash = legacy_attached = resolves = assigned = 0;
    try_nested = try_cross_thread = unrelated_hash = block = 0;
    present = allow = 1;
}
int main(void) {
    struct si_canonical_api api = {{blacklisted, allowed},
                                   {construct, destroy, update, get_digest},
                                   copy_bytes,
                                   assign,
                                   resolve,
                                   hash,
                                   attached,
                                   find};
    struct si_native_payload payload;
    uint32_t id;
    const char *reason = NULL;
    assert(si_canonical_init(&identity, &api));
    reset(&payload);
    /* Running-owner observation never consults changing USB admission state
     * or the stock attached-ID collision counter/history name update. */
    allow = 0;
    block = 1;
    assert(si_canonical_usb_observation_diagnostic(&identity, &row, &payload, row.id, &reason));
    assert(!strcmp(reason, "matched"));
    assert(!resolves && !legacy_hash && !legacy_attached && assigned == 1);
    assert(!strcmp((char *)payload.address, canonical));
    assert(payload.method == 0 && row.payload.connection == SI_NATIVE_CONNECTION_WLAN);
    strcpy((char *)payload.serial, "A-bC013");
    assert(!si_canonical_usb_observation_diagnostic(&identity, &row, &payload, row.id, &reason));
    assert(!strcmp(reason, "serial_mismatch"));
    assert(!resolves && assigned == 1);
    reset(&payload);
    row.payload.connection = SI_NATIVE_CONNECTION_USB;
    assert(!si_canonical_usb_observation(&identity, &row, &payload, row.id));
    reset(&payload);
    row.payload.address[0] = '0';
    assert(!si_canonical_usb_observation_diagnostic(&identity, &row, &payload, row.id, &reason));
    assert(!strcmp(reason, "row_address_mismatch"));
    reset(&payload);
    payload.vendor = 0xabcd;
    assert(!si_canonical_usb_observation(&identity, &row, &payload, row.id));
    reset(&payload);
    /* Early USB classification: method is still zero at stock addUniqueID. */
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && id == row.id);
    assert(assigned == 1 && !legacy_hash && !legacy_attached);
    assert(!strcmp((char *)payload.address, canonical));
    assert(!identity.payload && !identity.proxy && !identity.serial_size);
    assert(identity.resolution.canonical && !strcmp(identity.resolution.reason, "allowed"));
    assert(identity.resolution.hash_called && identity.resolution.hash_canonical);
    assert(identity.resolution.lookup_seen && identity.resolution.lookup_id == row.id);
    assert(!identity.resolution.native_attached_called && !identity.resolution.attached_result);
    assert(!identity.resolution.active && !identity.resolution.input);
    reset(&payload);
    payload.connection = SI_NATIVE_CONNECTION_WLAN;
    payload.method = SI_NATIVE_METHOD_CARPLAY;
    row.payload.connection = SI_NATIVE_CONNECTION_USB;
    assert(si_canonical_resolve(&identity, &row, &payload, 1, &id) && id == row.id);
    assert(assigned == 1 && !legacy_hash && !legacy_attached);
    reset(&payload);
    block = 1;
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && id == row.id + 1);
    assert(legacy_hash == 1 && legacy_attached == 1 && !assigned);
    assert(!identity.resolution.canonical && !strcmp(identity.resolution.reason, "blacklisted"));
    assert(identity.resolution.hash_called && !identity.resolution.hash_canonical);
    assert(identity.resolution.native_attached_called && identity.resolution.attached_result);
    assert(!identity.resolution.active && !identity.resolution.input);
    reset(&payload);
    allow = 0;
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && legacy_hash == 1);
    assert(!strcmp(identity.resolution.reason, "not_allowed"));
    reset(&payload);
    payload.vendor = 0xabcd;
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && legacy_hash == 1);
    reset(&payload);
    strcpy((char *)row.payload.serial, "A-bC013");
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && id == row.id + 1);
    assert(assigned == 1 && legacy_attached == 1);
    reset(&payload);
    strcpy((char *)row.payload.address, "7BBD5E395F6B8F44BFA4B7178061FD53");
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && legacy_attached == 1);
    reset(&payload);
    row.payload.method = 0;
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && legacy_attached == 1);
    reset(&payload);
    present = 0;
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && legacy_attached == 1);
    reset(&payload);
    payload.serial[0] = 0;
    id = 0xdeadbeef;
    assert(!si_canonical_resolve(&identity, &row, &payload, 0, &id));
    assert(!resolves && id == 0xdeadbeef);
    assert(!identity.resolution.active && !identity.resolution.input);
    reset(&payload);
    assert(!si_canonical_resolve(&identity, &row, &payload, 1, &id) && !resolves);
    reset(&payload);
    try_nested = try_cross_thread = unrelated_hash = 1;
    assert(si_canonical_resolve(&identity, &row, &payload, 0, &id) && id == row.id);
    assert(resolves == 1 && legacy_hash == 2 && legacy_attached == 1 && assigned == 1);
    assert(si_canonical_attached(&identity, &row, row.id) == 1);
    si_canonical_hash(&identity, &row, payload.vendor, payload.product, payload.serial,
                      payload.address);
    assert(legacy_hash == 3 && legacy_attached == 2);
    return 0;
}
