#ifndef WLAN_INTERFACE_H
#define WLAN_INTERFACE_H
/* Receiver transport MAC, never a copied USB carplay0 address. */
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <stddef.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "../airplay/plist.h"

#define WIF_MAC_BYTES 6u
#define WIF_MAC_TEXT_BYTES (WIF_MAC_BYTES * 3u - 1u)
#define WIF_MAC_MULTICAST_MASK 1u

struct wif_diagnostic {
    const char *stage, *reason;
    int error;
    char interface_name[IFNAMSIZ];
    unsigned entries, ipv4_entries, link_entries, bind_matches, matching_links;
    unsigned link_length, name_length, address_length;
    size_t plist_mac_length;
};

static int wif_failure(struct wif_diagnostic *d, const char *reason) {
    d->reason = reason;
    return 0;
}

static int wif_select(const struct ifaddrs *list, struct in_addr bind,
                      unsigned char mac[WIF_MAC_BYTES], struct wif_diagnostic *d) {
    const struct ifaddrs *p;
    const char *name = NULL;
    unsigned found = 0, nonzero = 0, i;
    memset(d, 0, sizeof(*d));
    d->stage = "select";
    d->reason = "selected";
    for (p = list; p; p = p->ifa_next) {
        d->entries++;
        if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET)
            d->ipv4_entries++;
        if (p->ifa_addr && p->ifa_addr->sa_family == AF_LINK)
            d->link_entries++;
    }
    for (p = list; p; p = p->ifa_next) {
        if (!p->ifa_addr || !p->ifa_name || p->ifa_addr->sa_family != AF_INET)
            continue;
        if (((const struct sockaddr_in *)p->ifa_addr)->sin_addr.s_addr != bind.s_addr)
            continue;
        d->bind_matches++;
        if (p->ifa_flags & IFF_LOOPBACK)
            return wif_failure(d, "bind_loopback");
        if (name && strcmp(name, p->ifa_name))
            return wif_failure(d, "bind_ambiguous");
        name = p->ifa_name;
        snprintf(d->interface_name, sizeof(d->interface_name), "%s", name);
    }
    if (!name)
        return wif_failure(d, "bind_ipv4_missing");
    for (p = list; p; p = p->ifa_next) {
        const struct sockaddr_dl *link;
        if (!p->ifa_addr || !p->ifa_name || strcmp(name, p->ifa_name) ||
            p->ifa_addr->sa_family != AF_LINK)
            continue;
        link = (const struct sockaddr_dl *)p->ifa_addr;
        d->matching_links++;
        d->link_length = link->sdl_len;
        d->name_length = link->sdl_nlen;
        d->address_length = link->sdl_alen;
        if (link->sdl_alen != WIF_MAC_BYTES)
            return wif_failure(d, "link_address_length");
        if (link->sdl_len <
            offsetof(struct sockaddr_dl, sdl_data) + (size_t)link->sdl_nlen + WIF_MAC_BYTES)
            return wif_failure(d, "link_record_short");
        /* Some interface enumerations repeat link records. Only conflicting
         * address bytes are ambiguous; never choose between different MACs. */
        if (found && memcmp(mac, LLADDR(link), WIF_MAC_BYTES))
            return wif_failure(d, "link_ambiguous");
        memcpy(mac, LLADDR(link), WIF_MAC_BYTES);
        found++;
    }
    if (!found)
        return wif_failure(d, "link_missing");
    if (mac[0] & WIF_MAC_MULTICAST_MASK)
        return wif_failure(d, "mac_multicast");
    for (i = 0; i < WIF_MAC_BYTES; i++)
        nonzero |= mac[i];
    return nonzero ? 1 : wif_failure(d, "mac_zero");
}

static int wif_patch(unsigned char *bytes, size_t size, const unsigned char mac[WIF_MAC_BYTES],
                     struct wif_diagnostic *d) {
    struct bp_view v;
    unsigned obj, device;
    const unsigned char *p, *other;
    size_t n, other_n;
    char text[WIF_MAC_TEXT_BYTES + 1u];
    d->stage = "patch";
    if (!bp_open(&v, bytes, size))
        return wif_failure(d, "plist_invalid");
    if (!bp_dict(&v, v.root, "macAddress", &obj))
        return wif_failure(d, "plist_mac_missing");
    if (!bp_bytes(&v, obj, BP_ASCII_STRING, &p, &n))
        return wif_failure(d, "plist_mac_type");
    d->plist_mac_length = n;
    if (n != WIF_MAC_TEXT_BYTES)
        return wif_failure(d, "plist_mac_length");
    /* Do not accidentally change a deduplicated deviceID string object. */
    if (bp_dict(&v, v.root, "deviceID", &device) &&
        bp_bytes(&v, device, BP_ASCII_STRING, &other, &other_n) && p == other)
        return wif_failure(d, "plist_device_id_alias");
    snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
             mac[4], mac[5]);
    memcpy(bytes + (p - bytes), text, WIF_MAC_TEXT_BYTES);
    d->reason = "updated";
    return 1;
}

/* 0: optional property absent; 1: refreshed; -1: cannot safely refresh. */
static int wif_refresh(unsigned char *bytes, size_t size, struct in_addr bind,
                       struct wif_diagnostic *d) {
    struct bp_view v;
    unsigned obj;
    struct ifaddrs *list = NULL;
    unsigned char mac[WIF_MAC_BYTES];
    int okay;
    memset(d, 0, sizeof(*d));
    d->stage = "info";
    d->reason = "plist_invalid";
    if (!bp_open(&v, bytes, size))
        return -1;
    if (!bp_dict(&v, v.root, "macAddress", &obj)) {
        d->reason = "not_advertised";
        return 0;
    }
    d->stage = "getifaddrs";
    if (getifaddrs(&list)) {
        d->error = errno;
        d->reason = "system_call_failed";
        return -1;
    }
    okay = wif_select(list, bind, mac, d);
    freeifaddrs(list);
    if (!okay || !wif_patch(bytes, size, mac, d))
        return -1;
    return 1;
}
#endif
