#ifndef BT_AP_ADDRESS_H
#define BT_AP_ADDRESS_H
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <string.h>
/* Select the current AP address, never a saved address or another interface.
 * Multiple distinct IPv4 addresses require an explicit policy, not list order. */
static int bt_ap_select_address(const struct ifaddrs *list, struct in_addr *address) {
    const struct ifaddrs *p;
    unsigned found = 0;
    for (p = list; p; p = p->ifa_next) {
        struct in_addr candidate;
        uint32_t host;
        if (!p->ifa_name || strcmp(p->ifa_name, "uap0") || !p->ifa_addr ||
            p->ifa_addr->sa_family != AF_INET)
            continue;
        if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK))
            continue;
        candidate = ((const struct sockaddr_in *)p->ifa_addr)->sin_addr;
        host = ntohl(candidate.s_addr);
        if (!host || host == 0xffffffffU || (host >> 24) == 127 || (host >> 28) >= 14)
            continue;
        if (found && address->s_addr != candidate.s_addr)
            return 0;
        *address = candidate;
        found = 1;
    }
    return found != 0;
}
static int bt_ap_current_address(char *text, size_t capacity) {
    struct ifaddrs *list = NULL;
    struct in_addr address;
    int okay;
    if (getifaddrs(&list))
        return 0;
    okay = bt_ap_select_address(list, &address);
    freeifaddrs(list);
    return okay && inet_ntop(AF_INET, &address, text, capacity) != NULL;
}
#endif
