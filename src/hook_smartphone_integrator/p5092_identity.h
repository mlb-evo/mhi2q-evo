#ifndef SI_P5092_IDENTITY_H
#define SI_P5092_IDENTITY_H
#include <stdint.h>

/* Internal firmware namespaces, not iAP2/DSI values. Proven by saved ARM. */
enum {
    SI_NATIVE_CONNECTION_USB = 1,
    SI_NATIVE_CONNECTION_WLAN = 2,
    SI_NATIVE_METHOD_CARPLAY = 2,
    SI_NATIVE_VENDOR_APPLE = 0x05ac,
    SI_PAYLOAD_VENDOR_OFFSET = 8,
    SI_PAYLOAD_PRODUCT_OFFSET = 10,
    SI_PAYLOAD_CONNECTION_OFFSET = 0x14,
    SI_PAYLOAD_METHOD_OFFSET = 0x18,
    SI_IDENTITY_QUERY_BYTES = SI_PAYLOAD_CONNECTION_OFFSET + sizeof(uint32_t)
};
struct si_identity_queries {
    unsigned (*blacklisted)(void *proxy, unsigned method, unsigned vendor, unsigned product);
    unsigned (*allowed)(void *proxy, unsigned method, unsigned apple);
};
/* Mirrors insertion's stock CarPlay classification before addUniqueID. Calls
 * read-only stock queries, does not change coding, VID/PID or other identities.
 * Caller must run on SI's event thread after the P5092 fingerprint gate. */
int si_identity_is_usb_carplay(const struct si_identity_queries *queries, void *proxy,
                               const void *payload);
int si_identity_is_usb_carplay_diagnostic(const struct si_identity_queries *queries, void *proxy,
                                          const void *payload, const char **reason);
#endif
