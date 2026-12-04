#include "../src/hook_btstack/bt_remote_name.h"
#include <assert.h>
#include <stdio.h>
static unsigned char borrowed[BRN_NAME_MAX_BYTES];
static int read_name(void *unused, uint32_t address, void *out, size_t n) {
    (void)unused;
    if (address != 0x20000)
        return 0;
    memcpy(out, borrowed, n);
    return 1;
}
static void result(struct brn_request *r, unsigned char n, uint32_t pointer) {
    unsigned char *c = (unsigned char *)r->command;
    c[BRN_NAME_LENGTH_OFFSET] = n;
    memcpy(c + BRN_NAME_POINTER_OFFSET, &pointer, sizeof(pointer));
}
int main(void) {
    struct brn_request r = {0};
    /* Independent literal firmware vectors, not an encoder round trip. */
    unsigned char event[12] = {0x1e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0};
    const unsigned char address[] = {6, 5, 4, 3, 2, 1};
    assert(brn_prepare(&r, "010203040506", 0x12345678));
    unsigned char *c = (unsigned char *)r.command;
    assert(!memcmp(c + 0x20, address, sizeof(address)));
    assert(c[0x1c] == 0x78 && c[0x1d] == 0x56 && c[0x1e] == 0x34 && c[0x1f] == 0x12);
    assert(!brn_prepare(&r, "010203040506", 0x12345678));
    memcpy(borrowed, "Phone \xd0\x9f", 8);
    result(&r, 8, 0x20000);
    event[0] = 0x46;
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_PENDING);
    event[0] = 0x1e;
    event[8] = 1;
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_PENDING);
    event[8] = 0;
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_READY && r.size == 8 && !memcmp(r.name, borrowed, 8));
    memset(borrowed, 'X', sizeof(borrowed));
    assert(!memcmp(r.name, "Phone \xd0\x9f", 8)); /* Callback-owned bytes copied. */
    r.state = BRN_RETIRED;
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_RETIRED);
    r.state = BRN_PENDING;
    event[1] = 4;
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_FAILED);
    event[1] = 0;
    r.state = BRN_PENDING;
    c[0x20] ^= 1;
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_FAILED);
    c[0x20] ^= 1;
    r.state = BRN_PENDING;
    result(&r, 0, 0);
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_READY && !r.size);
    r.state = BRN_PENDING;
    result(&r, 1, 0x20001);
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_FAILED);
    r.state = BRN_PENDING;
    borrowed[0] = 0xff;
    result(&r, 1, 0x20000);
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_FAILED);
    r.state = BRN_PENDING;
    borrowed[0] = 0;
    brn_complete(&r, 0x10000, event, read_name, NULL);
    assert(r.state == BRN_FAILED);
    puts("BT Remote Name command: literal ABI, address, callback ownership, Unicode, failures and "
         "late result PASS");
    return 0;
}
