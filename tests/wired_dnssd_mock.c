/* Host-only DNS-SD ABI fixture; never opens a daemon connection. */
#include "../src/carplay_manager/dnssd/abi.h"
#include <arpa/inet.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
struct _DNSServiceRef_t {
    int pipe[2], service;
    cp_dnssd_record_callback record_cb;
    cp_dnssd_service_callback service_cb;
    void *context;
};
static int mode, refs, address_delivered;
void wired_mock_mode(int value) {
    assert(!refs);
    mode = value;
    address_delivered = 0;
}
int wired_mock_refs(void) {
    return refs;
}
static DNSServiceRef allocate(int service) {
    DNSServiceRef r = calloc(1, sizeof(*r));
    assert(r && !pipe(r->pipe));
    r->service = service;
    refs++;
    return r;
}
DNSServiceErrorType DNSServiceCreateConnection(DNSServiceRef *r) {
    if (mode == 1) {
        *r = (void *)1; /* Undefined output on failure must not be retained. */
        return -1;
    }
    *r = allocate(0);
    return 0;
}
DNSServiceErrorType DNSServiceRegisterRecord(DNSServiceRef r, DNSRecordRef *record,
                                             DNSServiceFlags flags, uint32_t index,
                                             const char *host, uint16_t type, uint16_t class_id,
                                             uint16_t size, const void *data, uint32_t ttl,
                                             cp_dnssd_record_callback cb, void *ctx) {
    assert(flags == 32 && index == 7 && type == 28 && class_id == 1 && size == 16 && ttl == 120);
    assert(!strcmp(host, "wcp-usb-021122334455.local."));
    unsigned char expected[16];
    assert(inet_pton(AF_INET6, "fe80::1234", expected) == 1 && !memcmp(data, expected, 16));
    if (mode == 2) {
        *record = (void *)1;
        return -1;
    }
    *record = (void *)r;
    r->record_cb = cb;
    r->context = ctx;
    assert(write(r->pipe[1], "R", 1) == 1);
    return 0;
}
DNSServiceErrorType DNSServiceRegister(DNSServiceRef *out, DNSServiceFlags flags, uint32_t index,
                                       const char *name, const char *type, const char *domain,
                                       const char *host, uint16_t port, uint16_t size,
                                       const void *data, cp_dnssd_service_callback cb, void *ctx) {
    assert(address_delivered && flags == 8 && index == 7 && ntohs(port) == 5000);
    assert(!strcmp(name, "CarPlay-USB-021122334455") && !strcmp(type, "_airplay._tcp") &&
           !strcmp(domain, "local.") && !strcmp(host, "wcp-usb-021122334455.local."));
    const char *expected[] = {"deviceid=02:11:22:33:44:55", "features=0x44440b80,0x1", "flags=0x4",
                              "model=AUDI 7369", "srcvers=950.7.1"};
    const unsigned char *p = data;
    unsigned used = 0;
    for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        size_t n = strlen(expected[i]);
        assert(used < size && p[used++] == n && n <= size - used);
        assert(!memcmp(p + used, expected[i], n));
        used += (unsigned)n;
    }
    assert(used == size);
    if (mode == 4) {
        *out = (void *)1;
        return -1;
    }
    DNSServiceRef r = *out = allocate(1);
    r->service_cb = cb;
    r->context = ctx;
    assert(write(r->pipe[1], "S", 1) == 1);
    return 0;
}
int DNSServiceRefSockFD(DNSServiceRef r) {
    return mode == 7 ? -1 : r->pipe[0];
}
DNSServiceErrorType DNSServiceProcessResult(DNSServiceRef r) {
    char byte;
    assert(read(r->pipe[0], &byte, 1) == 1);
    if (mode == 6) {
        return -1;
    }
    if (r->service) {
        r->service_cb(r, 2, mode == 5 ? -1 : 0, "name", "_airplay._tcp", "local.", r->context);
    } else {
        address_delivered = 1;
        r->record_cb(r, (void *)r, 2, mode == 3 ? -1 : 0, r->context);
    }
    return 0;
}
void DNSServiceRefDeallocate(DNSServiceRef r) {
    assert(r && r != (void *)1);
    close(r->pipe[0]);
    close(r->pipe[1]);
    free(r);
    refs--;
}
