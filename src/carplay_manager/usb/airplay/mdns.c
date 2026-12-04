#define _POSIX_C_SOURCE 200809L
#include "mdns.h"
#include "../../../common/async_log.h"
#include <errno.h>
#include <sys/socket.h>
#include <stdio.h>
#include <string.h>
#ifndef WIRED_MDNS_TEST
static const struct cp_dnssd_paths paths = {WIRED_MDNS_DAEMON, WIRED_MDNS_RUNTIME,
                                            WIRED_MDNS_PIDFILE, WIRED_MDNS_SOCKET};
#endif
void usb_airplay_mdns_stop(struct usb_airplay_mdns *m, uint64_t now) {
    if (m->dns.published) {
        cp_log_puts("wired_mdns=withdrawn");
    }
    cp_dnssd_unload(&m->dns);
    cp_dnssd_daemon_stop(&m->daemon, now, WIRED_MDNS_STOP_TIMEOUT_MS);
    struct cp_dnssd_daemon daemon = m->daemon;
    memset(m, 0, sizeof(*m));
    m->daemon = daemon;
}
int usb_airplay_mdns_reap(struct usb_airplay_mdns *m, uint64_t now) {
    return cp_dnssd_daemon_reap(&m->daemon, now);
}
int usb_airplay_mdns_open(struct usb_airplay_mdns *m, const char *library,
                          const struct sockaddr_in6 *local, unsigned port,
                          const struct carplay_info_device *info) {
    if (m->dns.library || m->daemon.child || !library || !*library || !local ||
        local->sin6_family != AF_INET6 || !local->sin6_scope_id ||
        !IN6_IS_ADDR_LINKLOCAL(&local->sin6_addr) || !port || port > UINT16_MAX || !info ||
        !memchr(info->device, 0, sizeof(info->device)) || !carplay_info_mac_valid(info->device)) {
        errno = EINVAL;
        return 0;
    }
    m->local = *local;
    m->port = port;
    char features[WI_BONJOUR_FEATURE_TEXT_BYTES];
    if (!carplay_info_feature_text(CARPLAY_INFO_WIRED, features, sizeof(features))) {
        return 0;
    }
    char compact[WI_MAC_BYTES * 2 + 1];
    unsigned at = 0;
    for (unsigned i = 0; i < WI_MAC_STRING_BYTES - 1; i++) {
        if (i % WI_MAC_GROUP_BYTES != WI_MAC_GROUP_BYTES - 1) {
            compact[at++] = info->device[i];
        }
    }
    compact[at] = 0;
    snprintf(m->host, sizeof(m->host), "wcp-usb-%s.local.", compact);
    snprintf(m->instance, sizeof(m->instance), "CarPlay-USB-%s", compact);
    if (!cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_size, WIRED_MDNS_TXT_DEVICE, info->device) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_size, WIRED_MDNS_TXT_FEATURES, features) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_size, WIRED_MDNS_TXT_FLAGS,
                      WIRED_MDNS_FLAGS_TEXT) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_size, WIRED_MDNS_TXT_MODEL, WI_MODEL) ||
        !cp_dnssd_txt(m->txt, sizeof(m->txt), &m->txt_size, WIRED_MDNS_TXT_VERSION,
                      WI_SOURCE_VERSION)) {
        goto failed;
    }
    if (!cp_dnssd_load(&m->dns, library, 0)) {
        goto failed;
    }
    return 1;
failed:
    usb_airplay_mdns_stop(m, 0);
    errno = ENOSYS;
    return 0;
}
int usb_airplay_mdns_tick(struct usb_airplay_mdns *m, uint64_t now) {
    if (m->daemon.child && usb_airplay_mdns_reap(m, now)) {
        cp_log_puts("wired_mdns=owned_daemon_exited");
        return 0;
    }
    unsigned was_published = m->dns.published;
    if (!m->dns.library || m->dns.error) {
        return 0;
    }
    if (!m->started) {
        m->started = 1;
        m->started_ms = now;
    }
    if (!m->dns.published &&
        (now < m->started_ms || now - m->started_ms >= WIRED_MDNS_START_TIMEOUT_MS)) {
        cp_log_puts("wired_mdns=publication_timeout");
        return 0;
    }
    if (!m->dns.address_ref) {
        if (now < m->retry_ms) {
            return 1;
        }
        m->retry_ms = now + WIRED_MDNS_RETRY_MS;
#ifndef WIRED_MDNS_TEST
        if (!cp_dnssd_daemon_ready(paths.socket, 0)) {
            cp_log_puts("wired_mdns=waiting_for_daemon");
            return cp_dnssd_daemon_start(&m->daemon, &paths);
        }
#endif
        int connected = cp_dnssd_connect(&m->dns);
        if (connected <= 0) {
            return !connected;
        }
        if (!cp_dnssd_register_address(
                &m->dns, m->local.sin6_scope_id, m->host, CP_DNSSD_DNS_TYPE_AAAA,
                &m->local.sin6_addr, sizeof(m->local.sin6_addr), WIRED_MDNS_ADDRESS_TTL_SECONDS)) {
            return 0;
        }
    }
    if (!cp_dnssd_process(&m->dns, NULL)) {
        return 0;
    }
    if (m->dns.address_ready && !m->dns.service_ref &&
        !cp_dnssd_register_service(&m->dns, m->local.sin6_scope_id, m->instance, WIRED_MDNS_SERVICE,
                                   WIRED_MDNS_DOMAIN, m->host, m->port, m->txt, m->txt_size)) {
        return 0;
    }
    int okay = cp_dnssd_process(&m->dns, NULL);
    if (okay && !was_published && m->dns.published) {
        cp_log_printf("wired_mdns=published interface=%u port=%u media_ready=0\n",
                      m->local.sin6_scope_id, m->port);
    }
    return okay;
}
