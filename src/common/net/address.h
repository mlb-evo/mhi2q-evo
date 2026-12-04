#ifndef CP_NET_ADDRESS_H
#define CP_NET_ADDRESS_H
#include <stdint.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/socket.h>
enum {
    CP_IP_V4 = 4,
    CP_IP_V6 = 6,
    CP_IP_V4_BYTES = 4,
    CP_IP_V6_BYTES = 16,
    CP_IP_WIRE_BYTES = 24,
    CP_IP_SCOPE_OFFSET = 4,
    CP_IP_ADDRESS_OFFSET = 8
};
/* Same-process representation; serialization below is explicit. Scope is the
 * live interface index for link-local IPv6, never part of the address bytes. */
struct cp_ip_address {
    uint32_t version, scope;
    unsigned char bytes[CP_IP_V6_BYTES];
};
static inline void cp_ip_v4(struct cp_ip_address *a, uint32_t network) {
    memset(a, 0, sizeof(*a));
    a->version = CP_IP_V4;
    memcpy(a->bytes, &network, CP_IP_V4_BYTES);
}
static inline void cp_ip_v6(struct cp_ip_address *a, const struct sockaddr_in6 *p) {
    memset(a, 0, sizeof(*a));
    a->version = CP_IP_V6;
    a->scope = p->sin6_scope_id;
    memcpy(a->bytes, &p->sin6_addr, CP_IP_V6_BYTES);
}
static inline int cp_ip_valid(const struct cp_ip_address *a, int wildcard) {
    static const unsigned char zero[CP_IP_V6_BYTES] = {0};
    if (a->version == CP_IP_V4) {
        return !a->scope &&
               !memcmp(a->bytes + CP_IP_V4_BYTES, zero, CP_IP_V6_BYTES - CP_IP_V4_BYTES) &&
               (wildcard || memcmp(a->bytes, zero, CP_IP_V4_BYTES));
    }
    if (a->version != CP_IP_V6) {
        return 0;
    }
    struct in6_addr ip;
    memcpy(&ip, a->bytes, sizeof(ip));
    return !IN6_IS_ADDR_MULTICAST(&ip) && !IN6_IS_ADDR_V4MAPPED(&ip) &&
           (!IN6_IS_ADDR_LINKLOCAL(&ip) || a->scope) && (wildcard || !IN6_IS_ADDR_UNSPECIFIED(&ip));
}
static inline socklen_t cp_ip_sockaddr(const struct cp_ip_address *a, unsigned port,
                                       struct sockaddr_storage *out) {
    memset(out, 0, sizeof(*out));
    if (port > UINT16_MAX || !cp_ip_valid(a, 1)) {
        return 0;
    }
    if (a->version == CP_IP_V4) {
        struct sockaddr_in *p = (void *)out;
        p->sin_family = AF_INET;
        p->sin_port = htons((uint16_t)port);
        memcpy(&p->sin_addr, a->bytes, CP_IP_V4_BYTES);
        return sizeof(*p);
    }
    struct sockaddr_in6 *p = (void *)out;
    p->sin6_family = AF_INET6;
    p->sin6_port = htons((uint16_t)port);
    p->sin6_scope_id = a->scope;
    memcpy(&p->sin6_addr, a->bytes, CP_IP_V6_BYTES);
    return sizeof(*p);
}
static inline int cp_ip_matches(const struct cp_ip_address *a, const struct sockaddr_storage *p) {
    if (a->version == CP_IP_V4 && p->ss_family == AF_INET) {
        return !memcmp(a->bytes, &((const struct sockaddr_in *)p)->sin_addr, CP_IP_V4_BYTES);
    }
    if (a->version == CP_IP_V6 && p->ss_family == AF_INET6) {
        const struct sockaddr_in6 *v6 = (const void *)p;
        return !memcmp(a->bytes, &v6->sin6_addr, CP_IP_V6_BYTES) &&
               (!IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr) || a->scope == v6->sin6_scope_id);
    }
    return 0;
}
static inline void cp_ip_encode(unsigned char p[CP_IP_WIRE_BYTES], const struct cp_ip_address *a) {
    memset(p, 0, CP_IP_WIRE_BYTES);
    p[0] = (unsigned char)a->version;
    for (unsigned i = 0; i < sizeof(a->scope); i++) {
        p[CP_IP_SCOPE_OFFSET + i] = (unsigned char)(a->scope >> (i * 8));
    }
    memcpy(p + CP_IP_ADDRESS_OFFSET, a->bytes, CP_IP_V6_BYTES);
}
static inline int cp_ip_decode(struct cp_ip_address *a, const unsigned char p[CP_IP_WIRE_BYTES]) {
    memset(a, 0, sizeof(*a));
    if (p[1] || p[2] || p[3]) {
        return 0;
    }
    a->version = p[0];
    for (unsigned i = 0; i < sizeof(a->scope); i++) {
        a->scope |= (uint32_t)p[CP_IP_SCOPE_OFFSET + i] << (i * 8);
    }
    memcpy(a->bytes, p + CP_IP_ADDRESS_OFFSET, CP_IP_V6_BYTES);
    return cp_ip_valid(a, 1);
}
#endif
