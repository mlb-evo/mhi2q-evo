#define _DARWIN_C_SOURCE 1
#include <assert.h>
#include <stdio.h>
#include "../src/hook_btstack/bt_ap_address.h"
int main(void) {
    struct ifaddrs first = {0}, second = {0};
    struct sockaddr_in a = {0}, b = {0};
    struct in_addr got;
    a.sin_family = b.sin_family = AF_INET;
    assert(inet_pton(AF_INET, "192.0.2.1", &a.sin_addr) == 1);
    assert(inet_pton(AF_INET, "192.0.2.2", &b.sin_addr) == 1);
    first.ifa_name = "uap0";
    first.ifa_flags = IFF_UP;
    first.ifa_addr = (struct sockaddr *)&a;
    assert(bt_ap_select_address(&first, &got) && got.s_addr == a.sin_addr.s_addr);
    first.ifa_flags = 0;
    assert(!bt_ap_select_address(&first, &got));
    first.ifa_flags = IFF_UP;
    first.ifa_name = "carplay0";
    assert(!bt_ap_select_address(&first, &got));
    first.ifa_name = "uap0";
    second = first;
    second.ifa_addr = (struct sockaddr *)&b;
    first.ifa_next = &second;
    assert(!bt_ap_select_address(&first, &got));
    second.ifa_name = "mlan0";
    assert(bt_ap_select_address(&first, &got));
    second.ifa_name = "uap0";
    b.sin_addr = a.sin_addr;
    assert(bt_ap_select_address(&first, &got));
    first.ifa_next = NULL;
    a.sin_addr.s_addr = 0;
    assert(!bt_ap_select_address(&first, &got));
    assert(inet_pton(AF_INET, "127.0.0.1", &a.sin_addr) == 1);
    assert(!bt_ap_select_address(&first, &got));
    {
        char text[1];
        assert(!bt_ap_current_address(text, sizeof(text)));
    }
    puts("Live AP IPv4: interface, up state, ambiguity and invalid addresses PASS");
    return 0;
}
