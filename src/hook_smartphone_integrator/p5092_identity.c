#include "p5092_identity.h"
#include <string.h>

int si_identity_is_usb_carplay_diagnostic(const struct si_identity_queries *q, void *proxy,
                                          const void *payload, const char **reason) {
    const unsigned char *p = payload;
    uint32_t connection;
    uint16_t vendor, product;
    *reason = "invalid_scope";
    if (!q || !q->blacklisted || !q->allowed || !proxy || !p)
        return 0;
    memcpy(&connection, p + SI_PAYLOAD_CONNECTION_OFFSET, sizeof(connection));
    memcpy(&vendor, p + SI_PAYLOAD_VENDOR_OFFSET, sizeof(vendor));
    memcpy(&product, p + SI_PAYLOAD_PRODUCT_OFFSET, sizeof(product));
    *reason = "connection_or_vendor";
    if (connection != SI_NATIVE_CONNECTION_USB || vendor != SI_NATIVE_VENDOR_APPLE)
        return 0;
    *reason = "blacklisted";
    if (q->blacklisted(proxy, SI_NATIVE_METHOD_CARPLAY, vendor, product))
        return 0;
    unsigned allowed = q->allowed(proxy, SI_NATIVE_METHOD_CARPLAY, 1) != 0;
    *reason = allowed ? "allowed" : "not_allowed";
    return allowed;
}

int si_identity_is_usb_carplay(const struct si_identity_queries *q, void *proxy,
                               const void *payload) {
    const char *reason;
    return si_identity_is_usb_carplay_diagnostic(q, proxy, payload, &reason);
}
