#include "../src/carplay_manager/dnssd/runtime.h"
#include <assert.h>
#include <string.h>
int main(void) {
    unsigned char bytes[512], before[512];
    uint16_t used = 0;
    memset(bytes, 0xa5, sizeof(bytes));
    assert(cp_dnssd_txt(bytes, sizeof(bytes), &used, "a", "b"));
    assert(used == 4 && !memcmp(bytes,
                                "\x03"
                                "a=b",
                                4));
    assert(cp_dnssd_txt(bytes, sizeof(bytes), &used, "x", ""));
    assert(used == 7 && !memcmp(bytes + 4,
                                "\x02"
                                "x=",
                                3));
    memcpy(before, bytes, sizeof(bytes));
    assert(!cp_dnssd_txt(bytes, used, &used, "no", "space"));
    assert(used == 7 && !memcmp(before, bytes, sizeof(bytes)));
    assert(!cp_dnssd_txt(bytes, sizeof(bytes), &used, "bad=key", "value"));
    assert(used == 7 && !memcmp(before, bytes, sizeof(bytes)));
    char maximum[254];
    memset(maximum, 'v', sizeof(maximum) - 1);
    maximum[sizeof(maximum) - 1] = 0;
    used = 0;
    assert(cp_dnssd_txt(bytes, 256, &used, "k", maximum));
    assert(used == 256 && bytes[0] == 255 && bytes[1] == 'k' && bytes[2] == '=');
    memcpy(before, bytes, sizeof(bytes));
    used = 0;
    assert(!cp_dnssd_txt(bytes, sizeof(bytes), &used, "kk", maximum));
    assert(!used && !memcmp(before, bytes, sizeof(bytes)));
    struct cp_dnssd_daemon borrowed = {0};
    cp_dnssd_daemon_stop(&borrowed, 100, 100);
    assert(cp_dnssd_daemon_reap(&borrowed, 200) && !borrowed.stopping);
    return 0;
}
