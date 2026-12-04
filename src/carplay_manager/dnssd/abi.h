#ifndef CP_DNSSD_ABI_H
#define CP_DNSSD_ABI_H
#include <stdint.h>
/* Public Apple DNS-SD C ABI subset, confirmed against P5092 libdns_sd.so.1.
 * Values match Apple's dns_sd.h; these are IPC/API constants, not policy. */
typedef struct _DNSServiceRef_t *DNSServiceRef;
typedef struct _DNSRecordRef_t *DNSRecordRef;
typedef uint32_t DNSServiceFlags;
typedef int32_t DNSServiceErrorType;
enum {
    CP_DNSSD_NO_ERROR = 0,
    CP_DNSSD_ADD = 2,
    CP_DNSSD_IPV4 = 1,
    CP_DNSSD_IPV6 = 2,
    CP_DNSSD_NO_AUTO_RENAME = 8,
    CP_DNSSD_UNIQUE = 0x20,
    CP_DNSSD_DNS_TYPE_A = 1,
    CP_DNSSD_DNS_TYPE_AAAA = 28,
    CP_DNSSD_DNS_CLASS_IN = 1,
    CP_DNSSD_TXT_ITEM_MAX = 255,
    CP_DNSSD_IPV4_BYTES = 4
};
typedef void (*cp_dnssd_service_callback)(DNSServiceRef, DNSServiceFlags, DNSServiceErrorType,
                                          const char *, const char *, const char *, void *);
typedef void (*cp_dnssd_record_callback)(DNSServiceRef, DNSRecordRef, DNSServiceFlags,
                                         DNSServiceErrorType, void *);
typedef void (*cp_dnssd_browse_callback)(DNSServiceRef, DNSServiceFlags, uint32_t,
                                         DNSServiceErrorType, const char *, const char *,
                                         const char *, void *);
typedef void (*cp_dnssd_resolve_callback)(DNSServiceRef, DNSServiceFlags, uint32_t,
                                          DNSServiceErrorType, const char *, const char *, uint16_t,
                                          uint16_t, const unsigned char *, void *);
struct sockaddr;
typedef void (*cp_dnssd_address_callback)(DNSServiceRef, DNSServiceFlags, uint32_t,
                                          DNSServiceErrorType, const char *,
                                          const struct sockaddr *, uint32_t, void *);
struct cp_dnssd_api {
    DNSServiceErrorType (*browse)(DNSServiceRef *, DNSServiceFlags, uint32_t, const char *,
                                  const char *, cp_dnssd_browse_callback, void *);
    DNSServiceErrorType (*resolve)(DNSServiceRef *, DNSServiceFlags, uint32_t, const char *,
                                   const char *, const char *, cp_dnssd_resolve_callback, void *);
    DNSServiceErrorType (*address)(DNSServiceRef *, DNSServiceFlags, uint32_t, uint32_t,
                                   const char *, cp_dnssd_address_callback, void *);
    DNSServiceErrorType (*connect)(DNSServiceRef *);
    DNSServiceErrorType (*record)(DNSServiceRef, DNSRecordRef *, DNSServiceFlags, uint32_t,
                                  const char *, uint16_t, uint16_t, uint16_t, const void *,
                                  uint32_t, cp_dnssd_record_callback, void *);
    DNSServiceErrorType (*service)(DNSServiceRef *, DNSServiceFlags, uint32_t, const char *,
                                   const char *, const char *, const char *, uint16_t, uint16_t,
                                   const void *, cp_dnssd_service_callback, void *);
    int (*socket_fd)(DNSServiceRef);
    DNSServiceErrorType (*process)(DNSServiceRef);
    void (*deallocate)(DNSServiceRef);
};
#endif
