#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dnssd/abi.h"
#include <assert.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
struct _DNSServiceRef_t {
    int pipe[2], kind;
    cp_dnssd_record_callback record_callback;
    cp_dnssd_service_callback service_callback;
    void *context;
};
static DNSServiceRef live[16];
static unsigned connects, records, services, frees;
static int fail_record, fail_service, fail_connect, strict;
static unsigned char last_txt[512];
static unsigned last_length;
static int injected;
static DNSServiceRef make_ref(void) {
    unsigned i;
    DNSServiceRef ref = calloc(1, sizeof(*ref));
    assert(ref && !pipe(ref->pipe));
    for (i = 0; i < 16; i++)
        if (!live[i]) {
            live[i] = ref;
            return ref;
        }
    abort();
}
static void queue(DNSServiceRef ref, char event) {
    assert(write(ref->pipe[1], &event, 1) == 1);
}
int32_t DNSServiceCreateConnection(DNSServiceRef *out) {
    connects++;
    if (fail_connect)
        return -65563;
    *out = make_ref();
    return 0;
}
int32_t DNSServiceRegisterRecord(DNSServiceRef ref, DNSRecordRef *out, uint32_t flags,
                                 uint32_t index, const char *host, uint16_t type, uint16_t rrclass,
                                 uint16_t length, const void *data, uint32_t ttl,
                                 cp_dnssd_record_callback callback, void *context) {
    static const unsigned char expected_ip[] = {127, 0, 0, 1};
    assert(flags == 32 && index && type == 1 && rrclass == 1 && length == 4 && ttl == 120);
    assert(!memcmp(data, expected_ip, 4));
    if (strict)
        assert(!strcmp(host, "wcp-01234567.local."));
    records++;
    *out = (DNSRecordRef)ref;
    ref->kind = 1;
    ref->record_callback = callback;
    ref->context = context;
    queue(ref, fail_record ? 'e' : 'r');
    return 0;
}
int32_t DNSServiceRegister(DNSServiceRef *out, uint32_t flags, uint32_t index, const char *name,
                           const char *type, const char *domain, const char *host, uint16_t port,
                           uint16_t length, const void *txt, cp_dnssd_service_callback callback,
                           void *context) {
    DNSServiceRef ref;
    const unsigned char *bytes = txt;
    size_t at = 0;
    assert(flags == 8 && index && ntohs(port));
    assert(!strcmp(type, "_airplay._tcp") && !strcmp(domain, "local."));
    if (strict)
        assert(!strcmp(host, "wcp-01234567.local."));
    if (strict)
        assert(!strcmp(name, "MMI-Probe-01234567"));
    assert(length > 0 && length <= sizeof(last_txt));
    memcpy(last_txt, txt, length);
    last_length = length;
    while (at < length) {
        unsigned n = bytes[at++];
        assert(n && n <= length - at);
        at += n;
    }
    services++;
    ref = *out = make_ref();
    ref->kind = 2;
    ref->service_callback = callback;
    ref->context = context;
    queue(ref, fail_service ? 'e' : 's');
    return 0;
}
int DNSServiceRefSockFD(DNSServiceRef ref) {
    const char *marker = getenv("WCP_TEST_DNSSD_BREAK_FILE");
    if (marker && !access(marker, F_OK) && !injected) {
        unsigned i;
        injected = 1;
        for (i = 0; i < 16; i++)
            if (live[i])
                queue(live[i], 'x');
    }
    return ref->pipe[0];
}
int32_t DNSServiceProcessResult(DNSServiceRef ref) {
    char event;
    assert(fcntl(ref->pipe[0], F_GETFD) & FD_CLOEXEC);
    assert(read(ref->pipe[0], &event, 1) == 1);
    if (event == 'x')
        return -65563;
    if (ref->kind == 1)
        ref->record_callback(ref, (DNSRecordRef)ref, 0, event == 'e' ? -65548 : 0, ref->context);
    if (ref->kind == 2)
        ref->service_callback(ref, 0, event == 'e' ? -65548 : 0, "MMI-Probe-01234567",
                              "_airplay._tcp", "local.", ref->context);
    return 0;
}
void DNSServiceRefDeallocate(DNSServiceRef ref) {
    unsigned i;
    for (i = 0; i < 16; i++)
        if (live[i] == ref)
            live[i] = NULL;
    close(ref->pipe[0]);
    close(ref->pipe[1]);
    free(ref);
    frees++;
}
unsigned wm_mock_count(unsigned slot) {
    switch (slot) {
    case 0:
        return connects;
    case 1:
        return records;
    case 2:
        return services;
    case 3:
        return frees;
    default:
        return 0;
    }
}
void wm_mock_fail(int connection, int record, int service) {
    fail_connect = connection;
    fail_record = record;
    fail_service = service;
}
void wm_mock_break(void) {
    unsigned i;
    for (i = 0; i < 16; i++)
        if (live[i])
            queue(live[i], 'x');
}

void wm_mock_strict(void) {
    strict = 1;
}
const unsigned char *wm_mock_txt(unsigned *length) {
    *length = last_length;
    return last_txt;
}

int32_t DNSServiceBrowse(DNSServiceRef *out, uint32_t flags, uint32_t index, const char *type,
                         const char *domain, cp_dnssd_browse_callback callback, void *context) {
    (void)flags;
    (void)index;
    (void)type;
    (void)domain;
    (void)callback;
    (void)context;
    *out = make_ref();
    return 0;
}
int32_t DNSServiceResolve(DNSServiceRef *out, uint32_t flags, uint32_t index, const char *name,
                          const char *type, const char *domain, cp_dnssd_resolve_callback callback,
                          void *context) {
    (void)out;
    (void)flags;
    (void)index;
    (void)name;
    (void)type;
    (void)domain;
    (void)callback;
    (void)context;
    return -65563;
}
int32_t DNSServiceGetAddrInfo(DNSServiceRef *out, uint32_t flags, uint32_t index, uint32_t protocol,
                              const char *host, cp_dnssd_address_callback callback, void *context) {
    (void)out;
    (void)flags;
    (void)index;
    (void)protocol;
    (void)host;
    (void)callback;
    (void)context;
    return -65563;
}
