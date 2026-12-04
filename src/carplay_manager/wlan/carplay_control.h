#ifndef WLAN_CARPLAY_CONTROL_H
#define WLAN_CARPLAY_CONTROL_H
#include "../dnssd/abi.h"
#include "../../common/carplay_control_target.h"
#include <netinet/in.h>
#include <sys/select.h>
#define WCC_SERVICE_TYPE "_carplay-ctrl._tcp"
#define WCC_CONNECT_PATH "/ctrl-int/1/connect"
enum {
    WCC_MAX_CANDIDATES = 8,
    WCC_DNS_NAME_BYTES = 256,
    WCC_HTTP_BYTES = 1024,
    WCC_HTTP_OK = 200,
    WCC_HTTP_STATUS_DIGITS = 3,
    WCC_HTTP_PREFIX_BYTES = 9,
    WCC_TXT_ID_PREFIX_BYTES = 3,
    WCC_IPV4_RESERVED_START = 0xe0000000u
};
struct wcc_client;
struct wcc_client *wcc_open(const struct cp_dnssd_api *, uint32_t, struct in_addr, const char *gate,
                            const char *token, const char *device);
void wcc_tick(struct wcc_client *, int authorised, int available, int busy, uint64_t now);
void wcc_select(struct wcc_client *, fd_set *, fd_set *, int *);
void wcc_process(struct wcc_client *, const fd_set *, const fd_set *, int busy);
void wcc_close(struct wcc_client *);
#endif
