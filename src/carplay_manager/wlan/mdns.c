#define _POSIX_C_SOURCE 200809L
#include "../../common/async_log.h"
#include "mdns.h"
#include "../profile/info.h"
#include "../dnssd/runtime.h"
#include "carplay_control.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define WM_PUBLIC_KEY_BYTES 32u
#define WM_RETRY_MS 2000u
#define WM_START_ATTEMPTS 100u
#define WM_START_DELAY_NS 100000000L
#define WM_STOP_GRACE_MS 2000u
#define WM_ADDRESS_TTL_SECONDS 120u
#define WM_SOCKET_PROBE_WAIT_MS 10u
#ifndef WCP_TEST_DNSSD_NO_DAEMON
static const struct cp_dnssd_paths paths = {CP_DNSSD_DAEMON, CP_DNSSD_RUNTIME, CP_DNSSD_PIDFILE,
                                            CP_DNSSD_SOCKET};
#endif
struct wm_client {
    struct wcc_client *control;
    struct cp_dnssd_client dns;
    struct cp_dnssd_daemon daemon;
    uint32_t interface_index;
    struct in_addr address;
    unsigned port, wanted;
    uint64_t retry_at;
    char instance[64], host[64];
    unsigned char txt[512];
    uint16_t txt_length;
};
static void disconnect(struct wm_client *m) {
    if (m->dns.published) {
        cp_log_puts("mdns_advertising=withdrawn");
    }
    cp_dnssd_disconnect(&m->dns);
}
static void child_poll(struct wm_client *m) {
    if (m->daemon.child && cp_dnssd_daemon_reap(&m->daemon, 0)) {
        disconnect(m);
    }
}
static int start_daemon(struct wm_client *m) {
#ifdef WCP_TEST_DNSSD_NO_DAEMON
    (void)m;
    return 0;
#else
    return cp_dnssd_daemon_start(&m->daemon, &paths);
#endif
}
static int connect_daemon(struct wm_client *m) {
#ifndef WCP_TEST_LOOPBACK_INFO
    if (!cp_dnssd_daemon_ready(paths.socket, WM_SOCKET_PROBE_WAIT_MS)) {
        return 0;
    }
#endif
    if (cp_dnssd_connect(&m->dns) != 1) {
        return 0;
    }
    if (m->dns.api.socket_fd(m->dns.address_ref) >= FD_SETSIZE) {
        cp_log_puts("mdns_daemon=descriptor_unselectable");
        cp_dnssd_disconnect(&m->dns);
        return 0;
    }
    cp_log_printf("mdns_daemon=available owned=%u\n", m->daemon.child != 0);
    return 1;
}
static uint32_t bound_interface(struct in_addr address) {
    struct ifaddrs *all, *p;
    uint32_t index = 0;
    if (getifaddrs(&all)) {
        return 0;
    }
    for (p = all; p; p = p->ifa_next) {
        if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET &&
            ((struct sockaddr_in *)p->ifa_addr)->sin_addr.s_addr == address.s_addr) {
#ifndef WCP_TEST_LOOPBACK_INFO
            if (strcmp(p->ifa_name, "uap0")) {
                continue;
            }
#endif
            index = if_nametoindex(p->ifa_name);
            break;
        }
    }
    freeifaddrs(all);
    return index;
}
struct wm_client *wm_open(struct in_addr address, unsigned port, const char *device,
                          const char *pairing, const unsigned char pk[32]) {
    struct wm_client *m = calloc(1, sizeof(*m));
    const char *library = CP_DNSSD_LIBRARY;
    char hex[WM_PUBLIC_KEY_BYTES * 2 + 1];
    char features[WI_BONJOUR_FEATURE_TEXT_BYTES];
    unsigned i;
    if (!m) {
        return NULL;
    }
#ifdef WCP_TEST_LOOPBACK_INFO
    library = getenv("WCP_TEST_DNSSD_LIBRARY");
    if (!library) {
        library = WCP_TEST_DNSSD_LIBRARY_DEFAULT;
    }
#endif
    if (!cp_dnssd_load(&m->dns, library, 1)) {
        goto fail;
    }
    m->address = address;
    m->port = port;
    m->interface_index = bound_interface(address);
    if (!m->interface_index || !port || port > UINT16_MAX) {
        goto fail;
    }
    snprintf(m->instance, sizeof(m->instance), "MMI-Probe-%.8s", pairing);
    snprintf(m->host, sizeof(m->host), "wcp-%.8s.local.", pairing);
    for (i = 0; i < WM_PUBLIC_KEY_BYTES; i++) {
        snprintf(hex + 2 * i, 3, "%02x", pk[i]);
    }
    if (!carplay_info_feature_text(CARPLAY_INFO_WIRELESS, features, sizeof(features))) {
        return 0;
    }
    if (!cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "deviceid", device) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "features", features) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "flags", "0x4") ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "model", WI_MODEL) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "srcvers", WI_SOURCE_VERSION) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "protovers", "1.1") ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "pi", pairing) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_length, "pk", hex)) {
        goto fail;
    }
    if (!connect_daemon(m)) {
        if (!start_daemon(m)) {
#ifdef WCP_TEST_DNSSD_NO_DAEMON
            goto fail;
#else
            if (!cp_dnssd_daemon_live(paths.pidfile)) {
                goto fail;
            }
#endif
        }
        for (i = 0; i < WM_START_ATTEMPTS; i++) {
            struct timespec delay = {0, WM_START_DELAY_NS};
            nanosleep(&delay, NULL);
            child_poll(m);

            if (connect_daemon(m)) {
                break;
            }
        }
        if (!m->dns.address_ref) {
            goto fail;
        }
    }
    return m;
fail:
    cp_log_puts("mdns_initialization=failed");
    wm_close(m);
    return NULL;
}
void wm_tick(struct wm_client *m, int authorised, uint64_t now) {
    if (!m) {
        return;
    }
    child_poll(m);
    if (!authorised && m->wanted) {
        disconnect(m);
        m->dns.error = 0;
        m->retry_at = 0;
    }
    m->wanted = authorised != 0;
    if (m->dns.error) {
        cp_log_printf("mdns_registration=retry error=%d\n", m->dns.error);
        disconnect(m);
        m->dns.error = 0;
        m->retry_at = now + WM_RETRY_MS;
    }
    if (now < m->retry_at) {
        return;
    }
    if (!m->dns.address_ref && !connect_daemon(m)) {
        (void)start_daemon(m);
        m->retry_at = now + WM_RETRY_MS;
        return;
    }
    if (!m->wanted) {
        return;
    }
    if (!cp_dnssd_register_address(&m->dns, m->interface_index, m->host, CP_DNSSD_DNS_TYPE_A,
                                   &m->address.s_addr, sizeof(m->address.s_addr),
                                   WM_ADDRESS_TTL_SECONDS)) {
        return;
    }
    if (m->dns.address_ready) {
        (void)cp_dnssd_register_service(&m->dns, m->interface_index, m->instance, "_airplay._tcp",
                                        "local.", m->host, m->port, m->txt, m->txt_length);
    }
}
int wm_select(struct wm_client *m, fd_set *readers, int *max_fd) {
    if (m) {
        (void)cp_dnssd_select(&m->dns, readers, max_fd);
    }
    return 1;
}
void wm_process(struct wm_client *m, const fd_set *readers) {
    if (!m) {
        return;
    }
    unsigned was_published = m->dns.published;
    (void)cp_dnssd_process(&m->dns, readers);
    if (!was_published && m->dns.published) {
        cp_log_printf("mdns_advertising=started backend=firmware_dnssd port=%u interface=%u\n",
                      m->port, m->interface_index);
    }
}
int wm_control_configure(struct wm_client *m, const char *gate, const char *token,
                         const char *device) {
    m->control = wcc_open(&m->dns.api, m->interface_index, m->address, gate, token, device);
    return m->control != NULL;
}
void wm_control_tick(struct wm_client *m, int authorised, int busy, uint64_t now) {
    if (m) {
        wcc_tick(m->control, authorised, m->dns.published && m->dns.address_ref && !m->dns.error,
                 busy, now);
    }
}
void wm_control_select(struct wm_client *m, fd_set *rd, fd_set *wr, int *max) {
    if (m) {
        wcc_select(m->control, rd, wr, max);
    }
}
void wm_control_process(struct wm_client *m, const fd_set *rd, const fd_set *wr, int busy) {
    if (m) {
        wcc_process(m->control, rd, wr, busy || m->dns.error);
    }
}
void wm_close(struct wm_client *m) {
    if (!m) {
        return;
    }
    wcc_close(m->control);
    disconnect(m);
    (void)cp_dnssd_daemon_finish(&m->daemon, WM_STOP_GRACE_MS);
    cp_dnssd_unload(&m->dns);
    free(m);
}
