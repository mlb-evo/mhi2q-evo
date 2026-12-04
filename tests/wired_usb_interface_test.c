/* Exercise the actual selector/invalidation path using synthetic getifaddrs. */
#define getifaddrs wired_test_getifaddrs
#define freeifaddrs wired_test_freeifaddrs
#define if_nametoindex wired_test_if_nametoindex
#include "../src/carplay_manager/usb/airplay/server.c"
#include <assert.h>
static struct ifaddrs ip, link_record;
static struct sockaddr_in6 address;
static struct {
    struct sockaddr_dl link;
    unsigned char extra[32];
} hardware;
static unsigned live_index;
int wired_test_getifaddrs(struct ifaddrs **out) {
    *out = &ip;
    return 0;
}
void wired_test_freeifaddrs(struct ifaddrs *p) {
    assert(p == &ip);
}
unsigned wired_test_if_nametoindex(const char *name) {
    assert(!strcmp(name, "carplay0"));
    return live_index;
}
static void reset(void) {
    memset(&ip, 0, sizeof(ip));
    memset(&link_record, 0, sizeof(link_record));
    memset(&address, 0, sizeof(address));
    memset(&hardware, 0, sizeof(hardware));
    live_index = 7;
    ip.ifa_next = &link_record;
    ip.ifa_name = link_record.ifa_name = (char *)"carplay0";
    ip.ifa_flags = IFF_UP;
    ip.ifa_addr = (struct sockaddr *)&address;
    address.sin6_family = AF_INET6;
    assert(inet_pton(AF_INET6, "fe80::1234", &address.sin6_addr) == 1);
    link_record.ifa_addr = (struct sockaddr *)&hardware.link;
    hardware.link.sdl_family = AF_LINK;
    hardware.link.sdl_index = live_index;
    hardware.link.sdl_len = sizeof(hardware);
    hardware.link.sdl_nlen = 8;
    hardware.link.sdl_alen = 6;
    const unsigned char mac[] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    memcpy(LLADDR(&hardware.link), mac, sizeof(mac));
}
static struct usb_airplay_server server;
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "wired_usb_interface_test"));
    struct sockaddr_in6 selected;
    unsigned char mac[WI_MAC_BYTES];
    reset();
    assert(usb_interface(&selected, mac) && selected.sin6_scope_id == 7);
    for (unsigned test = 0; test < 6; test++) {
        reset();
        switch (test) {
        case 0:
            live_index = 0;
            break;
        case 1:
            ip.ifa_flags = 0;
            break;
        case 2:
            address.sin6_addr = in6addr_loopback;
            break;
        case 3:
            ip.ifa_next = NULL;
            break;
        case 4:
            hardware.link.sdl_alen = 5;
            break;
        case 5:
            hardware.link.sdl_len = 1;
            break;
        }
        assert(!usb_interface(&selected, mac));
    }
    for (unsigned test = 0; test < 4; test++) {
        reset();
        usb_airplay_server_init(&server);
        assert(usb_interface(&server.local, mac) && carplay_info_device_init(&server.info, mac));
        server.active = server.usb_bound = 1;
        server.usb_epoch = 9;
        switch (test) {
        case 0:
            live_index = hardware.link.sdl_index = 8;
            break;
        case 1:
            assert(inet_pton(AF_INET6, "fe80::5678", &address.sin6_addr) == 1);
            break;
        case 2:
            LLADDR(&hardware.link)[5] ^= 1;
            break;
        case 3:
            ip.ifa_flags = 0;
            break;
        }
        assert(!usb_airplay_server_tick(&server, 9, 1, 100) && server.error == ESTALE);
        assert(!server.active && !server.usb_bound && usb_airplay_server_reap(&server, 101));
    }
    cp_log_puts(
        "Wired USB interface: live address/MAC/index validation and replacement revocation passed");
    cp_log_stop();
    return 0;
}
