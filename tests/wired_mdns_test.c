#include "../src/carplay_manager/usb/airplay/mdns.h"
#include "../src/common/async_log.h"
#include <arpa/inet.h>
#include <assert.h>
#include <dlfcn.h>
#include <string.h>
#include <unistd.h>
static struct usb_airplay_mdns mdns;
int main(int argc, char **argv) {
    assert(argc == 2 && !cp_log_start(STDERR_FILENO, "wired_mdns_test"));
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    assert(library);
    void (*mode)(int) = NULL;
    int (*refs)(void) = NULL;
    *(void **)(&mode) = dlsym(library, "wired_mock_mode");
    *(void **)(&refs) = dlsym(library, "wired_mock_refs");
    assert(mode && refs);
    struct sockaddr_in6 address;
    memset(&address, 0, sizeof(address));
    address.sin6_family = AF_INET6;
    address.sin6_scope_id = 7;
    assert(inet_pton(AF_INET6, "fe80::1234", &address.sin6_addr) == 1);
    struct carplay_info_device info;
    const unsigned char mac[] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    assert(carplay_info_device_init(&info, mac));
    for (int test = 0; test <= 7; test++) {
        mode(test);
        assert(usb_airplay_mdns_open(&mdns, argv[1], &address, 5000, &info));
        assert(!usb_airplay_mdns_open(&mdns, argv[1], &address, 5000, &info));
        int okay = usb_airplay_mdns_tick(&mdns, 100);
        if (!test) {
            assert(okay && mdns.dns.published && refs() == 2);
            assert(usb_airplay_mdns_tick(&mdns, 200));
        } else if (test == 1) {
            assert(okay && !mdns.dns.published && !refs());
            assert(!usb_airplay_mdns_tick(&mdns, 10100));
        } else {
            assert(!okay && !mdns.dns.published);
        }
        usb_airplay_mdns_stop(&mdns, 200);
        assert(usb_airplay_mdns_reap(&mdns, 200));
        usb_airplay_mdns_stop(&mdns, 200);
        assert(usb_airplay_mdns_reap(&mdns, 200));
        assert(!refs());
    }
    mode(0);
    address.sin6_scope_id = 0;
    assert(!usb_airplay_mdns_open(&mdns, argv[1], &address, 5000, &info));
    address.sin6_scope_id = 7;
    assert(!usb_airplay_mdns_open(&mdns, "/no-such-dnssd-library", &address, 5000, &info));
    assert(!mdns.dns.library && !refs());
    dlclose(library);
    cp_log_puts(
        "Wired DNS-SD: scoped AAAA/service/TXT, callbacks, errors, timeout and cleanup passed");
    cp_log_stop();
    return 0;
}
