#define _DARWIN_C_SOURCE 1
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <ifaddrs.h>

static struct ifaddrs *fixture_list;
static int fixture_error, fixture_frees;
static int fixture_getifaddrs(struct ifaddrs **list) {
    if (fixture_error) {
        errno = fixture_error;
        return -1;
    }
    *list = fixture_list;
    return 0;
}
static void fixture_freeifaddrs(struct ifaddrs *list) {
    assert(list == fixture_list);
    fixture_frees++;
    errno = EBUSY; /* Validation failures must not report stale libc errno. */
}
#define getifaddrs fixture_getifaddrs
#define freeifaddrs fixture_freeifaddrs
#include "../src/carplay_manager/wlan/interface.h"
int main(void) {
    struct ifaddrs ip = {0}, link = {0}, other = {0};
    struct sockaddr_in addr = {0};
    struct sockaddr_dl dl = {0}, other_dl = {0};
    struct wif_diagnostic diagnostic = {0};
    struct bp_writer w;
    struct bp_view v;
    unsigned keys[2], values[2], obj;
    size_t n, len;
    const unsigned char *p;
    unsigned char mac[6], expected[] = {2, 3, 4, 5, 6, 7};
    addr.sin_family = AF_INET;
    assert(inet_pton(AF_INET, "192.0.2.1", &addr.sin_addr) == 1);
    ip.ifa_name = "uap0";
    ip.ifa_addr = (struct sockaddr *)&addr;
    ip.ifa_next = &link;
    link.ifa_name = "uap0";
    link.ifa_addr = (struct sockaddr *)&dl;
    dl.sdl_family = AF_LINK;
    dl.sdl_len = sizeof(dl);
    dl.sdl_alen = 6;
    memcpy(LLADDR(&dl), expected, 6);
    assert(wif_select(&ip, addr.sin_addr, mac, &diagnostic) && !memcmp(mac, expected, 6));
    assert(!strcmp(diagnostic.interface_name, "uap0"));
    assert(diagnostic.entries == 2 && diagnostic.ipv4_entries == 1 && diagnostic.link_entries == 1);
    assert(diagnostic.bind_matches == 1 && diagnostic.matching_links == 1);
    assert(!wif_select(NULL, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "bind_ipv4_missing"));
    link.ifa_name = "other";
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "link_missing"));
    link.ifa_name = "uap0";
    other = ip;
    other.ifa_name = "other";
    other.ifa_next = NULL;
    link.ifa_next = &other;
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "bind_ambiguous"));
    link.ifa_next = NULL;
    ip.ifa_flags = IFF_LOOPBACK;
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "bind_loopback"));
    ip.ifa_flags = 0;
    dl.sdl_len = 2;
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "link_record_short"));
    assert(diagnostic.link_length == 2 && diagnostic.address_length == 6);
    dl.sdl_len = sizeof(dl);
    dl.sdl_alen = 5;
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "link_address_length"));
    dl.sdl_alen = 6;
    other = link;
    link.ifa_next = &other;
    assert(wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(diagnostic.matching_links == 2 && !memcmp(mac, expected, 6));
    other_dl = dl;
    other.ifa_addr = (struct sockaddr *)&other_dl;
    ((unsigned char *)LLADDR(&other_dl))[WIF_MAC_BYTES - 1u] ^= 1u;
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "link_ambiguous"));
    other_dl = dl;
    other_dl.sdl_alen = WIF_MAC_BYTES - 1u;
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "link_address_length"));
    other_dl = dl;
    fixture_list = &ip;
    link.ifa_next = NULL;
    memset(LLADDR(&dl), 0, 6);
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "mac_zero"));
    memcpy(LLADDR(&dl), expected, 6);
    ((unsigned char *)LLADDR(&dl))[0] = 1;
    assert(!wif_select(&ip, addr.sin_addr, mac, &diagnostic));
    assert(!strcmp(diagnostic.reason, "mac_multicast"));
    memcpy(LLADDR(&dl), expected, 6);
    bp_init(&w);
    keys[0] = bp_text(&w, "deviceID");
    values[0] = bp_text(&w, "02:00:00:00:00:01");
    keys[1] = bp_text(&w, "macAddress");
    values[1] = bp_text(&w, "02:00:22:44:66:88");
    assert(bp_finish(&w, bp_object(&w, keys, values, 2), &n));
    fixture_error = EIO;
    assert(wif_refresh(w.bytes, n, addr.sin_addr, &diagnostic) == -1);
    assert(!strcmp(diagnostic.stage, "getifaddrs"));
    assert(!strcmp(diagnostic.reason, "system_call_failed") && diagnostic.error == EIO);
    assert(fixture_frees == 0);
    fixture_error = 0;
    fixture_list = &ip;
    assert(wif_refresh(w.bytes, n, addr.sin_addr, &diagnostic) == 1);
    assert(!strcmp(diagnostic.stage, "patch") && !strcmp(diagnostic.reason, "updated"));
    assert(diagnostic.error == 0 && fixture_frees == 1);
    other = link;
    link.ifa_next = &other;
    assert(wif_refresh(w.bytes, n, addr.sin_addr, &diagnostic) == 1);
    assert(diagnostic.matching_links == 2 && !strcmp(diagnostic.reason, "updated"));
    link.ifa_next = NULL;
    assert(fixture_frees == 2);
    fixture_list = &link;
    assert(wif_refresh(w.bytes, n, addr.sin_addr, &diagnostic) == -1);
    assert(!strcmp(diagnostic.stage, "select"));
    assert(!strcmp(diagnostic.reason, "bind_ipv4_missing") && diagnostic.error == 0);
    assert(fixture_frees == 3);
    assert(wif_patch(w.bytes, n, expected, &diagnostic));
    assert(bp_open(&v, w.bytes, n));
    assert(bp_dict(&v, v.root, "macAddress", &obj) && bp_bytes(&v, obj, 5, &p, &len));
    assert(len == 17 && !memcmp(p, "02:03:04:05:06:07", 17));
    assert(bp_dict(&v, v.root, "deviceID", &obj) && bp_bytes(&v, obj, 5, &p, &len));
    assert(!memcmp(p, "02:00:00:00:00:01", 17));
    bp_init(&w);
    keys[0] = bp_text(&w, "deviceID");
    values[0] = bp_text(&w, "02:00:00:00:00:01");
    keys[1] = bp_text(&w, "macAddress");
    values[1] = values[0];
    assert(bp_finish(&w, bp_object(&w, keys, values, 2), &n));
    assert(!wif_patch(w.bytes, n, expected, &diagnostic));
    assert(!strcmp(diagnostic.stage, "patch"));
    assert(!strcmp(diagnostic.reason, "plist_device_id_alias"));
    keys[1] = bp_text(&w, "macAddress");
    values[1] = bp_text(&w, "short");
    assert(bp_finish(&w, bp_object(&w, keys, values, 2), &n));
    assert(!wif_patch(w.bytes, n, expected, &diagnostic));
    assert(!strcmp(diagnostic.reason, "plist_mac_length") && diagnostic.plist_mac_length == 5);
    values[1] = bp_int(&w, 1);
    assert(bp_finish(&w, bp_object(&w, keys, values, 2), &n));
    assert(!wif_patch(w.bytes, n, expected, &diagnostic));
    assert(!strcmp(diagnostic.reason, "plist_mac_type"));
    bp_init(&w);
    assert(bp_finish(&w, bp_object(&w, NULL, NULL, 0), &n));
    assert(wif_refresh(w.bytes, n, addr.sin_addr, &diagnostic) == 0);
    assert(!strcmp(diagnostic.reason, "not_advertised"));
    assert(!wif_patch(w.bytes, n, expected, &diagnostic));
    assert(!strcmp(diagnostic.reason, "plist_mac_missing"));
    assert(wif_refresh(w.bytes, 0, addr.sin_addr, &diagnostic) == -1);
    assert(!strcmp(diagnostic.stage, "info") && !strcmp(diagnostic.reason, "plist_invalid"));
    assert(!wif_patch(w.bytes, 0, expected, &diagnostic));
    assert(!strcmp(diagnostic.reason, "plist_invalid"));
    puts(
        "Interface MAC: address binding, ambiguity, bounds, plist update and stable deviceID PASS");
    return 0;
}
