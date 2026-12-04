#include "../src/carplay_manager/iap2/iap2_phone.h"
#include <assert.h>
#include <string.h>
/* Independent literal wire vectors; no production encoder. */
static const unsigned char ringing[] = {0, 6, 0, 0, '1', 0, 0, 6, 0, 1, 'A', 0, 0,   5,
                                        0, 2, 2, 0, 5,   0, 3, 1, 0, 6, 0,   4, 'a', 0};
static const unsigned char active[] = {0, 5, 0, 2, 4, 0, 6, 0, 4, 'a', 0};
static const unsigned char held[] = {0, 5, 0, 2, 5, 0, 6, 0, 4, 'a', 0};
static const unsigned char disconnected[] = {0, 5, 0, 2, 0, 0, 6, 0, 4, 'a', 0};
static int update(struct iap2_phone_state *s, unsigned id, const unsigned char *p, size_t n) {
    enum iap2_phone_family family;
    return iap2_phone_apply_message(s, id, p, n, &family);
}
int main(void) {
    struct iap2_phone_state s = {0}, before;
    struct iap2_phone_update u;
    enum iap2_phone_family family;
    const unsigned char no_calls[] = {0, 5, 0, 2, 0};
    assert(!s.calls.valid);
    assert(update(&s, 0x4155, no_calls, sizeof(no_calls)) && s.calls.valid && !s.calls.count);
    assert(iap2_phone_apply_message(&s, 0x4155, ringing, sizeof(ringing), &family) &&
           family == IAP2_PHONE_CALLS && s.calls.count == 1);
    assert(s.calls.items[0].status == 2 && s.calls.items[0].direction == 1);
    assert(update(&s, 0x4155, active, sizeof(active)) && !strcmp(s.calls.items[0].name, "A"));
    assert(update(&s, 0x4155, held, sizeof(held)) && s.calls.items[0].status == 5);
    assert(update(&s, 0x4155, held, sizeof(held)) && s.calls.count == 1);
    unsigned char second[sizeof(ringing)];
    memcpy(second, ringing, sizeof(second));
    second[sizeof(second) - 2] = 'b';
    assert(update(&s, 0x4155, second, sizeof(second)) && s.calls.count == 2);
    before = s;
    family = IAP2_PHONE_POWER;
    assert(!iap2_phone_apply_message(&s, 0x4155, no_calls, sizeof(no_calls), &family) &&
           family == IAP2_PHONE_POWER && !memcmp(&s, &before, sizeof(s)));
    assert(update(&s, 0x4155, disconnected, sizeof(disconnected)) && s.calls.count == 1);
    assert(update(&s, 0x4155, ringing, sizeof(ringing)) &&
           s.calls.count == 2); /* identifier reuse */
    const unsigned char empty_name[] = {0, 5, 0, 1, 0, 0, 5, 0, 2, 4, 0, 6, 0, 4, 'a', 0};
    assert(update(&s, 0x4155, empty_name, sizeof(empty_name)) && !s.calls.items[1].name[0]);
    const unsigned char comm[] = {0, 5, 0, 0, 0, 0, 5,   0, 1, 4, 0, 5, 0,
                                  2, 0, 0, 6, 0, 4, 'C', 0, 0, 5, 0, 5, 1};
    assert(iap2_phone_apply_message(&s, 0x4158, comm, sizeof(comm), &family) &&
           family == IAP2_PHONE_COMMUNICATIONS &&
           iap2_phone_communications_valid(&s.communications));
    const unsigned char signal[] = {0, 5, 0, 0, 5};
    assert(update(&s, 0x4158, signal, sizeof(signal)) && s.communications.signal == 5 &&
           !strcmp(s.communications.carrier, "C"));
    const unsigned char noncellular[] = {0, 5, 0, 5, 0};
    assert(update(&s, 0x4158, noncellular, sizeof(noncellular)) &&
           !iap2_phone_communications_valid(&s.communications));
    const unsigned char power[] = {0, 5, 0, 4, 0, 0, 5, 0, 5, 1, 0, 6, 0, 6, 0, 100};
    assert(iap2_phone_apply_message(&s, 0xae01, power, sizeof(power), &family) &&
           family == IAP2_PHONE_POWER && s.power.level == 100 && s.power.charging == 1);
    const unsigned char power_zero[] = {0, 6, 0, 6, 0, 0};
    assert(update(&s, 0xae01, power_zero, sizeof(power_zero)) && s.power.level == 0 &&
           s.power.charging == 1);
    const unsigned char unknown[] = {0, 4, 0xff, 0xff};
    assert(update(&s, 0xae01, unknown, sizeof(unknown)));
    const unsigned char bad[][8] = {{0, 3, 0, 0},    {0, 9, 0, 0},
                                    {0, 5, 0, 5, 3}, {0, 6, 0, 6, 0, 101},
                                    {0, 5, 0, 4, 2}, {0, 8, 0, 6, 0, 1, 0, 0}};
    const unsigned sizes[] = {4, 4, 5, 6, 5, 8};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        before = s;
        family = IAP2_PHONE_CALLS;
        assert(!iap2_phone_apply_message(&s, 0xae01, bad[i], sizes[i], &family) &&
               family == IAP2_PHONE_CALLS && !memcmp(&s, &before, sizeof(s)));
    }
    const unsigned char duplicate[] = {0, 5, 0, 0, 1, 0, 5, 0, 0, 2};
    assert(!iap2_phone_decode(0x4158, duplicate, sizeof(duplicate), &u));
    const unsigned char bad_utf8[] = {0, 7, 0, 4, 0xc0, 0x80, 0};
    assert(!iap2_phone_decode(0x4158, bad_utf8, sizeof(bad_utf8), &u));
    const unsigned char embedded_nul[] = {0, 7, 0, 4, 0, 'x', 0};
    assert(!iap2_phone_decode(0x4158, embedded_nul, sizeof(embedded_nul), &u));
    const unsigned char unterminated[] = {0, 5, 0, 4, 'x'};
    assert(!iap2_phone_decode(0x4158, unterminated, sizeof(unterminated), &u));
    const unsigned char unicode[] = {0, 7, 0, 4, 0xc3, 0xa9, 0};
    assert(iap2_phone_decode(0x4158, unicode, sizeof(unicode), &u));
    /* Independent boundary vectors: 255 bytes plus NUL accepted; 256 rejected. */
    unsigned char boundary[261];
    memset(boundary, 'x', sizeof(boundary));
    boundary[0] = 1;
    boundary[1] = 4;
    boundary[2] = 0;
    boundary[3] = 4;
    boundary[259] = 0;
    assert(iap2_phone_decode(0x4158, boundary, 260, &u));
    assert(strlen(u.value.communications.carrier) == 255);
    boundary[1] = 5;
    boundary[259] = 'x';
    boundary[260] = 0;
    assert(!iap2_phone_decode(0x4158, boundary, sizeof(boundary), &u));
    unsigned char unknown_status[sizeof(ringing)];
    memcpy(unknown_status, ringing, sizeof(ringing));
    /* Literal status TLV precedes direction and UUID in this vector. */
    unknown_status[16] = 0xff;
    assert(!iap2_phone_decode(0x4155, unknown_status, sizeof(unknown_status), &u));
    for (unsigned n = 0; n < sizeof(ringing); ++n) {
        if (n == 6 || n == 12 || n == 17 || n == 22)
            continue;
        assert(!iap2_phone_decode(0x4155, ringing, n, &u));
    }
    /* Accepted strings are owned and never point into the input. */
    assert(iap2_phone_decode(0x4155, second, sizeof(second), &u));
    memset(second, 0, sizeof(second));
    assert(!strcmp(u.value.call.uuid, "b") && !strcmp(u.value.call.name, "A"));
    memset(&s, 0, sizeof(s));
    for (unsigned i = 0; i < 8; ++i) {
        unsigned char packet[sizeof(ringing)];
        memcpy(packet, ringing, sizeof(packet));
        packet[sizeof(packet) - 2] = (unsigned char)('a' + i);
        assert(update(&s, 0x4155, packet, sizeof(packet)));
    }
    unsigned char ninth[sizeof(ringing)];
    memcpy(ninth, ringing, sizeof(ninth));
    ninth[sizeof(ninth) - 2] = 'z';
    before = s;
    assert(!update(&s, 0x4155, ninth, sizeof(ninth)) && !memcmp(&s, &before, sizeof(s)));
    return 0;
}
