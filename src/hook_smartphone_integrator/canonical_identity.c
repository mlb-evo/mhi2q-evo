#include "canonical_identity.h"
#include <string.h>

static int event_thread(const struct si_canonical_identity *identity) {
    return identity && pthread_equal(identity->event_thread, pthread_self());
}

int si_canonical_init(struct si_canonical_identity *identity, const struct si_canonical_api *api) {
    if (!identity || !api || !api->queries.blacklisted || !api->queries.allowed ||
        !api->md5.construct || !api->md5.destroy || !api->md5.update || !api->md5.digest ||
        !api->utf8_copy || !api->assign_address || !api->resolve || !api->hash || !api->attached ||
        !api->find)
        return 0;
    memset(identity, 0, sizeof(*identity));
    identity->event_thread = pthread_self();
    identity->api = *api;
    return 1;
}

int si_canonical_resolve(struct si_canonical_identity *identity, void *proxy,
                         struct si_native_payload *payload, unsigned wireless, uint32_t *id) {
    uint32_t resolved;
    int canonical;
    if (!event_thread(identity) || !proxy || !payload || !id || identity->payload)
        return 0;
    memset(&identity->resolution, 0, sizeof(identity->resolution));
    identity->resolution.reason = "wireless";
    if (wireless) {
        if (payload->connection != SI_NATIVE_CONNECTION_WLAN ||
            !(payload->method & SI_NATIVE_METHOD_CARPLAY))
            return 0;
        canonical = 1;
    } else {
        canonical = si_identity_is_usb_carplay_diagnostic(&identity->api.queries, proxy, payload,
                                                          &identity->resolution.reason);
    }
    identity->resolution.canonical = canonical;
    if (!canonical) {
        identity->resolution.input = payload;
        identity->resolution.active = 1;
        *id = identity->api.resolve(proxy, payload);
        identity->resolution.active = 0;
        identity->resolution.input = NULL;
        return 1;
    }
    if (!identity->api.utf8_copy(payload->serial, identity->serial, sizeof(identity->serial),
                                 &identity->serial_size) ||
        !si_md5_address(&identity->api.md5, identity->serial, identity->serial_size,
                        identity->address))
        return 0;
    identity->proxy = proxy;
    identity->payload = payload;
    identity->resolution.input = payload;
    identity->resolution.active = 1;
    resolved = identity->api.resolve(proxy, payload);
    identity->resolution.active = 0;
    identity->resolution.input = NULL;
    identity->payload = NULL;
    identity->proxy = NULL;
    identity->serial_size = 0;
    memset(identity->serial, 0, sizeof(identity->serial));
    memset(identity->address, 0, sizeof(identity->address));
    *id = resolved;
    return 1;
}

int si_canonical_usb_serial_matches(struct si_canonical_identity *identity, void *proxy,
                                    const void *native_serial, uint32_t id, char *digest,
                                    const char **reason) {
    unsigned char serial[SI_MD5_SERIAL_MAX_BYTES], known[SI_MD5_SERIAL_MAX_BYTES];
    unsigned char address[SI_MD5_ADDRESS_BYTES];
    size_t size = 0, known_size = 0, address_size = 0;
#define OBSERVE_REQUIRE(condition, stage)                                                          \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            if (reason)                                                                            \
                *reason = stage;                                                                   \
            return 0;                                                                              \
        }                                                                                          \
    } while (0)
    OBSERVE_REQUIRE(event_thread(identity), "thread");
    OBSERVE_REQUIRE(proxy && native_serial && !identity->payload, "scope");
    const struct si_native_record *row = identity->api.find(proxy, id);
    OBSERVE_REQUIRE(row && row->id == id, "row_missing");
    OBSERVE_REQUIRE(row->payload.connection == SI_NATIVE_CONNECTION_WLAN, "row_connection");
    OBSERVE_REQUIRE(row->payload.method & SI_NATIVE_METHOD_CARPLAY, "row_method");
    OBSERVE_REQUIRE(identity->api.utf8_copy(native_serial, serial, sizeof(serial), &size),
                    "input_serial_read");
    OBSERVE_REQUIRE(size, "input_serial_empty");
    OBSERVE_REQUIRE(identity->api.utf8_copy(row->payload.serial, known, sizeof(known), &known_size),
                    "row_serial_read");
    OBSERVE_REQUIRE(size == known_size, "serial_size_mismatch");
    OBSERVE_REQUIRE(!memcmp(serial, known, size), "serial_mismatch");
    OBSERVE_REQUIRE(si_md5_address(&identity->api.md5, serial, size, digest), "digest");
    OBSERVE_REQUIRE(
        identity->api.utf8_copy(row->payload.address, address, sizeof(address), &address_size),
        "row_address_read");
    OBSERVE_REQUIRE(address_size == SI_MD5_ADDRESS_BYTES, "row_address_size");
    OBSERVE_REQUIRE(!memcmp(address, digest, address_size), "row_address_mismatch");
    if (reason) {
        *reason = "matched";
    }
    return 1;
#undef OBSERVE_REQUIRE
}

int si_canonical_usb_observation_diagnostic(struct si_canonical_identity *identity, void *proxy,
                                            struct si_native_payload *payload, uint32_t id,
                                            const char **reason) {
    char digest[SI_MD5_ADDRESS_BYTES + 1];
    if (!payload || payload->connection != SI_NATIVE_CONNECTION_USB ||
        payload->vendor != SI_NATIVE_VENDOR_APPLE) {
        if (reason) {
            *reason = "usb_scope";
        }
        return 0;
    }
    if (!si_canonical_usb_serial_matches(identity, proxy, payload->serial, id, digest, reason)) {
        return 0;
    }
    identity->api.assign_address(payload->address, digest);
    return 1;
}

int si_canonical_usb_observation(struct si_canonical_identity *identity, void *proxy,
                                 struct si_native_payload *payload, uint32_t id) {
    return si_canonical_usb_observation_diagnostic(identity, proxy, payload, id, NULL);
}

void si_canonical_hash(struct si_canonical_identity *identity, void *proxy, unsigned vendor,
                       unsigned product, const void *serial, void *address) {
    const struct si_native_payload *payload = identity->payload;
    if (event_thread(identity) && payload && identity->proxy == proxy &&
        serial == payload->serial && address == payload->address && vendor == payload->vendor &&
        product == payload->product) {
        identity->resolution.hash_called = 1;
        identity->resolution.hash_canonical = 1;
        identity->api.assign_address(address, identity->address);
        return;
    }
    const struct si_native_payload *input = identity->resolution.input;
    if (event_thread(identity) && identity->resolution.active && input && serial == input->serial &&
        address == input->address && vendor == input->vendor && product == input->product) {
        identity->resolution.hash_called = 1;
        identity->resolution.hash_canonical = 0;
    }
    identity->api.hash(proxy, vendor, product, serial, address);
}

static unsigned stock_attached(struct si_canonical_identity *identity, void *proxy, uint32_t id) {
    unsigned result = identity->api.attached(proxy, id);
    if (event_thread(identity) && identity->resolution.active) {
        identity->resolution.native_attached_called = 1;
        identity->resolution.attached_result = result;
    }
    return result;
}

unsigned si_canonical_attached(struct si_canonical_identity *identity, void *proxy, uint32_t id) {
    struct si_native_record *row;
    unsigned char serial[SI_MD5_SERIAL_MAX_BYTES], address[SI_MD5_ADDRESS_BYTES];
    size_t serial_size = 0, address_size = 0;
    if (event_thread(identity) && identity->resolution.active) {
        identity->resolution.lookup_seen = 1;
        identity->resolution.lookup_id = id;
        identity->resolution.native_attached_called = 0;
    }
    if (!event_thread(identity) || !identity->payload || identity->proxy != proxy)
        return stock_attached(identity, proxy, id);
    row = identity->api.find(proxy, id);
    if (!row || !(row->payload.method & SI_NATIVE_METHOD_CARPLAY) ||
        (row->payload.connection != SI_NATIVE_CONNECTION_USB &&
         row->payload.connection != SI_NATIVE_CONNECTION_WLAN) ||
        !identity->api.utf8_copy(row->payload.address, address, sizeof(address), &address_size) ||
        address_size != SI_MD5_ADDRESS_BYTES ||
        memcmp(address, identity->address, SI_MD5_ADDRESS_BYTES) ||
        !identity->api.utf8_copy(row->payload.serial, serial, sizeof(serial), &serial_size) ||
        serial_size != identity->serial_size || memcmp(serial, identity->serial, serial_size))
        return stock_attached(identity, proxy, id);
    identity->resolution.attached_result = 0;
    /* Preserve the persisted same-phone ID rather than appending the counter
     * to its digest. Transport ownership is resolved separately before upsert. */
    return 0;
}
