#include "../src/common/carplay_bt_bootstrap.h"
#include <assert.h>
#include <string.h>
int main(void) {
    /* Independent literal: CBT1 version 2 LISTENING gen7 seq2, pid4242,
     * launch 0x0102030405060708, port7000, public key bytes0..31. */
    const unsigned char vector[] = {
        0x43, 0x42, 0x54, 0x31, 2,  4,  0,  0,  0,  0,  0,  0,  0,    7,    0,  0,  0,  0,  0,
        0,    0,    2,    0,    0,  0,  0,  0,  0,  0x10, 0x92, 1,  2,  3,  4,  5,  6,  7,  8,
        0x1b, 0x58, 0,    1,    2,  3,  4,  5,  6,  7,    8,    9,  10, 11, 12, 13, 14, 15, 16,
        17,   18,   19,   20,   21, 22, 23, 24, 25, 26, 27, 28,   29,   30, 31};
    struct cp_bt_message m = {0}, out, before;
    m.opcode = CP_BT_LISTENING;
    m.generation = 7;
    m.sequence = 2;
    m.listener.pid = 4242;
    m.listener.launch = 0x0102030405060708ULL;
    m.listener.port = 7000;
    for (size_t i = 0; i < sizeof(m.listener.public_key); ++i)
        m.listener.public_key[i] = (unsigned char)i;
    unsigned char wire[CP_BT_FRAME_MAX_BYTES];
    assert(sizeof(vector) == 72 && cp_bt_encode(&m, wire, sizeof(wire)) == sizeof(vector));
    assert(!memcmp(wire, vector, sizeof(vector)));
    memset(&before, 0x77, sizeof(before));
    size_t used;
    for (size_t n = 0; n < sizeof(vector); ++n) {
        out = before;
        used = 999;
        assert(cp_bt_decode(vector, n, &out, &used) == CP_BT_INCOMPLETE);
        assert(used == 999 && !memcmp(&out, &before, sizeof(out)));
    }
    assert(cp_bt_decode(vector, sizeof(vector), &out, &used) == CP_BT_COMPLETE && used == 72);
    assert(cp_bt_listener_same(&m.listener, &out.listener));
    for (unsigned n = 0; n < 8; ++n) {
        memcpy(wire, vector, sizeof(vector));
        if (n == 0)
            wire[5] = 6;
        if (n == 1)
            wire[4] = 1; /* Version 1 framing is refused. */
        if (n == 2)
            wire[23] = 1;
        if (n == 3) {
            memset(wire + 26, 0, 4);
            wire[29] = 1;
        }
        if (n == 4)
            memset(wire + 30, 0, 8);
        if (n == 5)
            memset(wire + 38, 0, 2);
        if (n == 6)
            memset(wire + 40, 0, 32);
        if (n == 7)
            wire[5] = 5; /* WITHDRAWN cannot retain endpoint/key. */
        out = before;
        used = 999;
        assert(cp_bt_decode(wire, sizeof(vector), &out, &used) == CP_BT_INVALID);
        assert(used == 999 && !memcmp(&out, &before, sizeof(out)));
    }
    struct cp_bt_listener empty = {0}, down = m.listener, changed = m.listener;
    assert(cp_bt_listener_transition(&empty, 0, &m.listener, 1));
    assert(cp_bt_listener_transition(&m.listener, 1, &m.listener, 1));
    ++changed.port;
    assert(!cp_bt_listener_transition(&m.listener, 1, &changed, 1));
    down.port = 0;
    memset(down.public_key, 0, sizeof(down.public_key));
    assert(cp_bt_listener_transition(&m.listener, 1, &down, 0));
    assert(!cp_bt_listener_transition(&down, 0, &m.listener, 1));
    changed = m.listener;
    ++changed.launch;
    assert(cp_bt_listener_transition(&down, 0, &changed, 1));
    changed = m.listener;
    --changed.launch;
    assert(!cp_bt_listener_transition(&m.listener, 1, &changed, 1));
    changed = m.listener;
    ++changed.pid;
    assert(!cp_bt_listener_transition(&m.listener, 1, &changed, 1));
    m.opcode = CP_BT_WITHDRAWN;
    m.listener = down;
    assert(cp_bt_encode(&m, wire, sizeof(wire)) == 72 && wire[5] == 5);
    assert(cp_bt_decode(wire, 72, &out, &used) == CP_BT_COMPLETE && !out.listener.port);
    return 0;
}
