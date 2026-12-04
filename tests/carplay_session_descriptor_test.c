#include "../src/common/carplay_session_descriptor.h"
#include <assert.h>
#include <string.h>

int main(void) {
    /* Independent literal vector, not generated with codec constants. */
    const unsigned char wire[] = {
        0x43, 0x53, 0x4d, 0x31, 0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x10, 0x92, 0x00, 0x00,
        0x00, 0x2a, 0x00, 0x00, 0x00, 0x02, 0xff, 0xff, 0xff, 0xff, 0x01, 0x02, 0x03, 0x04,
        0x05, 0x06, 0x07, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01};
    struct cp_session_descriptor d, previous;
    unsigned char out[sizeof(wire) + 1];
    assert(cp_session_descriptor_decode(wire, sizeof(wire), &d));
    assert(d.transport == CP_SESSION_WLAN && d.pid == 4242 && d.device == 42);
    assert(d.connector == CP_SESSION_CONNECTOR_NEW && d.usb_slot == CP_SESSION_NO_USB_SLOT);
    assert(d.launch == UINT64_C(0x0102030405060708) && d.revision == 2 && d.epoch == 3 &&
           d.generation == UINT64_C(0x0807060504030201));
    assert(cp_session_descriptor_encode(&d, out, sizeof(out)) == sizeof(wire));
    assert(!memcmp(out, wire, sizeof(wire)));
    previous = d;
    for (size_t size = 0; size < sizeof(wire); ++size) {
        assert(!cp_session_descriptor_decode(wire, size, &d));
        assert(cp_session_descriptor_same(&d, &previous));
    }
    for (unsigned i = 0; i < 8; ++i) {
        memcpy(out, wire, sizeof(wire));
        out[i] = 0xff;
        assert(!cp_session_descriptor_decode(out, sizeof(wire), &d));
        assert(cp_session_descriptor_same(&d, &previous));
    }
    assert(!cp_session_descriptor_decode(out, sizeof(out), &d));
    memset(out, 0xab, sizeof(out));
    assert(!cp_session_descriptor_encode(&d, out, sizeof(wire) - 1));
    for (unsigned i = 0; i < sizeof(out); ++i)
        assert(out[i] == 0xab);
    /* The same physical connector2 can carry explicit USB or WLAN. */
    d.transport = CP_SESSION_USB;
    assert(!cp_session_descriptor_valid(&d));
    d.usb_slot = 0;
    assert(cp_session_descriptor_valid(&d));
    assert(cp_session_descriptor_encode(&d, out, sizeof(out)) == sizeof(wire));
    assert(out[5] == 1 && out[19] == 2 && out[23] == 0);
    d.transport = CP_SESSION_WLAN;
    assert(!cp_session_descriptor_valid(&d));
    d = previous;
    d.pid = UINT32_MAX;
    assert(!cp_session_descriptor_valid(&d));
    d = previous;
    d.launch = 0;
    assert(!cp_session_descriptor_valid(&d));
    d = previous;
    d.device = 0;
    assert(!cp_session_descriptor_valid(&d));
    return 0;
}
