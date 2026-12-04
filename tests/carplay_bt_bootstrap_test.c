#include "../src/common/carplay_bt_bootstrap.h"
#include <assert.h>
#include <string.h>
int main(void) {
    /* Independent literal CBT1 version 2 offer (no flags field): generation7,
     * sequence1, token32, IPv4, deviceMAC, BT MAC, serial A and name Phone. */
    const unsigned char vector[] = {
        0x43, 0x42, 0x54, 0x31, 2,   1,   0,   0,   0,   0,   0,   0,   0,   7,   0,   0,
        0,    0,    0,    0,    0,   1,   0,   1,   0,   5,   'a', 'a', 'a', 'a', 'a', 'a',
        'a',  'a',  'a',  'a',  'a', 'a', 'a', 'a', 'a', 'a', 'a', 'a', 'a', 'a', 'a', 'a',
        'a',  'a',  'a',  'a',  'a', 'a', 'a', 'a', 'a', 'a', 192, 168, 1,   1,   0,   1,
        2,    3,    4,    5,    6,   7,   8,   9,   10,  11,  'A', 'P', 'h', 'o', 'n', 'e'};
    struct cp_bt_message m = {0}, decoded;
    m.opcode = CP_BT_OFFER;
    m.generation = 7;
    m.sequence = 1;
    memset(m.bootstrap.token, 'a', sizeof(m.bootstrap.token));
    const unsigned char ip[] = {192, 168, 1, 1}, device[] = {0, 1, 2, 3, 4, 5},
                        bt[] = {6, 7, 8, 9, 10, 11};
    memcpy(m.bootstrap.ip, ip, sizeof(ip));
    memcpy(m.bootstrap.device, device, sizeof(device));
    memcpy(m.bootstrap.address, bt, sizeof(bt));
    m.bootstrap.serial[0] = 'A';
    m.bootstrap.serial_size = 1;
    memcpy(m.bootstrap.name, "Phone", 5);
    m.bootstrap.name_size = 5;
    unsigned char wire[CP_BT_FRAME_MAX_BYTES];
    assert(cp_bt_encode(&m, wire, sizeof(wire)) == sizeof(vector));
    assert(!memcmp(wire, vector, sizeof(vector)));
    struct cp_bt_message before;
    memset(&before, 0x77, sizeof(before));
    for (size_t i = 0; i < sizeof(vector); ++i) {
        size_t used = 987;
        decoded = before;
        assert(cp_bt_decode(vector, i, &decoded, &used) == CP_BT_INCOMPLETE);
        assert(used == 987 && !memcmp(&decoded, &before, sizeof(before)));
    }
    size_t used;
    assert(cp_bt_decode(vector, sizeof(vector), &decoded, &used) == CP_BT_COMPLETE &&
           used == sizeof(vector));
    assert(decoded.generation == 7 && decoded.sequence == 1);
    assert(decoded.bootstrap.name_size == 5 && !memcmp(decoded.bootstrap.name, "Phone", 5));
    for (unsigned scenario = 0; scenario < 9; ++scenario) {
        memcpy(wire, vector, sizeof(vector));
        switch (scenario) {
        case 0:
            wire[4] = 3;
            break;
        case 1:
            wire[5] = 9;
            break;
        case 2:
            wire[4] = 1; /* Version 1 framing, with its flags field, is refused. */
            break;
        case 3:
            wire[13] = 0;
            break;
        case 4:
            wire[21] = 0;
            break;
        case 5:
            wire[22] = 1;
            break;
        case 6:
            wire[26] = 'z';
            break;
        case 7:
            wire[74] = 0;
            break;
        case 8:
            wire[75] = 0xff;
            break;
        }
        decoded = before;
        used = 987;
        assert(cp_bt_decode(wire, sizeof(vector), &decoded, &used) == CP_BT_INVALID);
        assert(used == 987 && !memcmp(&decoded, &before, sizeof(before)));
    }
    m.opcode = CP_BT_HEARTBEAT;
    m.sequence = 2;
    const unsigned char heartbeat[] = {0x43, 0x42, 0x54, 0x31, 2, 2, 0, 0, 0, 0, 0, 0, 0,
                                       7,    0,    0,    0,    0, 0, 0, 0, 2, 0, 0, 0, 0};
    assert(cp_bt_encode(&m, wire, sizeof(wire)) == sizeof(heartbeat));
    assert(!memcmp(wire, heartbeat, sizeof(heartbeat)));
    wire[25] = 1;
    assert(cp_bt_decode(wire, sizeof(heartbeat), &decoded, &used) == CP_BT_INVALID);
    return 0;
}
