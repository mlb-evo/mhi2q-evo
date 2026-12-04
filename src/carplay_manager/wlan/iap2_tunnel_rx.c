#include "iap2_tunnel_rx.h"
#include <string.h>

static void iap2_tunnel_wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--)
        *v++ = 0;
}
static int iap2_tunnel_fail(struct iap2_tunnel_rx *r, enum iap2_tunnel_error error) {
    r->error = error;
    r->closed = 1;
    iap2_tunnel_wipe(r->frame, sizeof(r->frame));
    iap2_tunnel_wipe(r->plain, sizeof(r->plain));
    iap2_tunnel_wipe(r->package, sizeof(r->package));
    r->frame_used = r->package_used = 0;
    return 0;
}
static uint32_t iap2_tunnel_read_u32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
int iap2_tunnel_init(struct iap2_tunnel_rx *r, iap2_tunnel_open_fn open, iap2_tunnel_iap_fn iap,
                     void *opaque) {
    if (!r)
        return 0;
    memset(r, 0, sizeof(*r));
    r->open = open;
    r->iap = iap;
    r->opaque = opaque;
    r->frame_need = 2;
    r->package_need = 4;
    if (!open || !iap)
        return iap2_tunnel_fail(r, IAP2_TUNNEL_STATE);
    return 1;
}
static int iap2_tunnel_receive_packages(struct iap2_tunnel_rx *r, const unsigned char *p,
                                        size_t n) {
    while (n) {
        size_t take = r->package_need - r->package_used;
        if (take > n)
            take = n;
        memcpy(r->package + r->package_used, p, take);
        r->package_used += take;
        p += take;
        n -= take;
        if (r->package_used != r->package_need)
            continue;
        if (r->package_need == 4) {
            uint32_t size = iap2_tunnel_read_u32(r->package);
            if (size < 32 || size > IAP2_TUNNEL_PACKAGE_MAX)
                return iap2_tunnel_fail(r, IAP2_TUNNEL_PACKAGE);
            r->package_need = size;
            continue;
        }
        if (iap2_tunnel_read_u32(r->package + 16) == 0x636f6d6d &&
            !r->iap(r->opaque, r->package + 32, r->package_need - 32))
            return iap2_tunnel_fail(r, IAP2_TUNNEL_SINK);
        iap2_tunnel_wipe(r->package, r->package_used);
        r->package_used = 0;
        r->package_need = 4;
    }
    return 1;
}
int iap2_tunnel_feed(struct iap2_tunnel_rx *r, const unsigned char *p, size_t n) {
    if (!r || r->closed)
        return 0;
    if (!r->open || !r->iap || (n && !p))
        return iap2_tunnel_fail(r, IAP2_TUNNEL_STATE);
    while (n) {
        size_t take = r->frame_need - r->frame_used, length;
        unsigned i;
        unsigned char nonce[12] = {0};
        if (take > n)
            take = n;
        memcpy(r->frame + r->frame_used, p, take);
        r->frame_used += take;
        p += take;
        n -= take;
        if (r->frame_used != r->frame_need)
            continue;
        if (r->frame_need == 2) {
            r->frame_need = 2 + (unsigned)r->frame[0] + ((unsigned)r->frame[1] << 8) + 16;
            continue;
        }
        if (r->exhausted)
            return iap2_tunnel_fail(r, IAP2_TUNNEL_COUNTER);
        length = r->frame_need - 18;
        for (i = 0; i < 8; i++)
            nonce[i + 4] = (unsigned char)(r->counter >> (8 * i));
        if (!r->open(r->opaque, nonce, r->frame, r->frame + 2, length + 16, r->plain))
            return iap2_tunnel_fail(r, IAP2_TUNNEL_AUTH);
        if (r->counter == UINT64_MAX)
            r->exhausted = 1;
        else
            r->counter++;
        if (!iap2_tunnel_receive_packages(r, r->plain, length))
            return 0;
        iap2_tunnel_wipe(r->plain, length);
        iap2_tunnel_wipe(r->frame, r->frame_used);
        r->frame_used = 0;
        r->frame_need = 2;
    }
    return 1;
}
int iap2_tunnel_finish(struct iap2_tunnel_rx *r) {
    if (!r || r->closed)
        return 0;
    if (r->frame_used || r->package_used)
        return iap2_tunnel_fail(r, IAP2_TUNNEL_TRUNCATED);
    r->closed = 1;
    return 1;
}
void iap2_tunnel_clear(struct iap2_tunnel_rx *r) {
    if (r) {
        iap2_tunnel_wipe(r, sizeof(*r));
        r->closed = 1;
    }
}
