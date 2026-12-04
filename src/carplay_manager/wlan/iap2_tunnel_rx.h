#ifndef IAP2_TUNNEL_RX_H
#define IAP2_TUNNEL_RX_H
#include <stddef.h>
#include <stdint.h>

/* Receive-only type-130 framing from xcertplay 8885cba. Not a listener or pairing
 * implementation. One instance per authenticated connection/key lifetime.
 * Never reinitialize a counter with the same key for a reconnect.
 * Large caller-owned context: allocate outside a small thread stack.
 * Single-threaded and non-reentrant: callbacks must not feed/clear this context.
 */
#define IAP2_TUNNEL_FRAME_MAX 65535u
#define IAP2_TUNNEL_PACKAGE_MAX 65568u /* implementation bound, not protocol maximum */
enum iap2_tunnel_error {
    IAP2_TUNNEL_OK,
    IAP2_TUNNEL_AUTH,
    IAP2_TUNNEL_PACKAGE,
    IAP2_TUNNEL_SINK,
    IAP2_TUNNEL_COUNTER,
    IAP2_TUNNEL_TRUNCATED,
    IAP2_TUNNEL_STATE
};
/* Must authenticate all 16 tag bytes BEFORE returning 1. Return 0 on any error.
 * sealed is ciphertext || tag; plaintext capacity equals sealed_size-16.
 * Keys belong to provider context; this decoder never fabricates a secret.
 */
typedef int (*iap2_tunnel_open_fn)(void *, const unsigned char nonce[12],
                                   const unsigned char aad[2], const unsigned char *sealed,
                                   size_t sealed_size, unsigned char *plain);
/* Borrowed bytes: consume/copy during callback. Return 0 on queue/backpressure
 * failure; connection becomes terminal rather than silently dropping bytes.
 * Bytes are iAP stream bytes, NOT necessarily one complete CSM/link packet.
 */
typedef int (*iap2_tunnel_iap_fn)(void *, const unsigned char *, size_t);
struct iap2_tunnel_rx {
    unsigned char frame[2 + IAP2_TUNNEL_FRAME_MAX + 16], plain[IAP2_TUNNEL_FRAME_MAX],
        package[IAP2_TUNNEL_PACKAGE_MAX];
    size_t frame_used, frame_need, package_used, package_need;
    uint64_t counter;
    unsigned exhausted, closed;
    enum iap2_tunnel_error error;
    iap2_tunnel_open_fn open;
    iap2_tunnel_iap_fn iap;
    void *opaque;
};
int iap2_tunnel_init(struct iap2_tunnel_rx *, iap2_tunnel_open_fn, iap2_tunnel_iap_fn, void *);
int iap2_tunnel_feed(struct iap2_tunnel_rx *, const unsigned char *, size_t);
int iap2_tunnel_finish(struct iap2_tunnel_rx *); /* EOF: partial frame/package is an error */
void iap2_tunnel_clear(struct iap2_tunnel_rx *); /* dispose buffers and callbacks */
#endif
