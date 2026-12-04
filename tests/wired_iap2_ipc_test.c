#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/usb/worker_ipc.h"
#include <assert.h>
int main(void) {
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    assert(cua_configure(pair[0]) && cua_configure(pair[1]));
    /* Independent little-endian CUA v2 CONTROL, token7, control session10. */
    const unsigned char literal[] = {0x31, 0x41, 0x55, 0x43, 2,    0,    0, 0, 3,    0,
                                     0,    0,    6,    0,    0,    0,    7, 0, 0,    0,
                                     10,   0,    0,    0,    0x40, 0x40, 0, 6, 0x50, 2};
    struct cua_message m;
    assert(send(pair[0], literal, sizeof(literal), 0) == sizeof(literal));
    assert(cua_receive(pair[1], &m) == 1 && m.op == CUA_CONTROL && m.token == 7 &&
           m.session == 10 && m.size == 6 && m.payload[5] == 2);
    unsigned char bad[sizeof(literal)];
    memcpy(bad, literal, sizeof(bad));
    bad[4] = 1; /* Retired worker protocol cannot bypass the Identity prelude. */
    assert(send(pair[0], bad, sizeof(bad), 0) == sizeof(bad));
    assert(cua_receive(pair[1], &m) == -1);
    assert(send(pair[0], literal, sizeof(literal) - 1, 0) == sizeof(literal) - 1);
    assert(cua_receive(pair[1], &m) == -1);
    unsigned char oversized[sizeof(m) + 1];
    memset(oversized, 0, sizeof(oversized));
    assert(send(pair[0], oversized, sizeof(oversized), 0) == sizeof(oversized));
    assert(cua_receive(pair[1], &m) == -1);
    unsigned sent = 0;
    int result;
    while ((result = cua_send(pair[0], CUA_CONTROL, 7, 10, literal + 24, 6)) == 1) {
        assert(++sent < 100000);
    }
    assert(!result && sent);
    for (unsigned i = 0; i < sent; ++i) {
        assert(cua_receive(pair[1], &m) == 1 && m.token == 7 && m.size == 6);
    }
    assert(cua_receive(pair[1], &m) == 0);
    close(pair[0]);
    close(pair[1]);
    return 0;
}
