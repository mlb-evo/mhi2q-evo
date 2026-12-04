#include "../tools/firmware/bt_peer_name.h"
#include <assert.h>
#include <stdio.h>

/* Sparse synthetic process memory, no real device identifiers or HU reads. */
static unsigned char slots[BPN_CACHE_SLOTS * BPN_SLOT_BYTES], clients[4][0x300], records[4][0x40],
    remotes[4][0x80];
static unsigned name_reads, changing, error_read;
static int read_memory(void *unused, uint32_t address, void *out, size_t size) {
    unsigned i;
    (void)unused;
    if (error_read)
        return 0;
    if (address >= BPN_CACHE_ADDRESS && address + size <= BPN_CACHE_ADDRESS + sizeof(slots)) {
        memcpy(out, slots + (address - BPN_CACHE_ADDRESS), size);
        if (size == BPN_NAME_STORAGE_BYTES && ++name_reads == 2 && changing)
            ((unsigned char *)out)[0] ^= 1;
        return 1;
    }
    for (i = 0; i < BPN_CACHE_SLOTS; i++) {
        uint32_t base = 0x1000000 + i * 0x1000;
        if (address >= base && address + size <= base + sizeof(clients[i])) {
            memcpy(out, clients[i] + (address - base), size);
            return 1;
        }
        base += 0x400;
        if (address >= base && address + size <= base + sizeof(records[i])) {
            memcpy(out, records[i] + (address - base), size);
            return 1;
        }
        base += 0x400;
        if (address >= base && address + size <= base + sizeof(remotes[i])) {
            memcpy(out, remotes[i] + (address - base), size);
            return 1;
        }
    }
    return 0;
}
static void word(unsigned char *p, uint32_t v) {
    memcpy(p, &v, sizeof(v));
}
static void peer(unsigned i, const unsigned char address[6], const char *name) {
    unsigned char *slot = slots + i * BPN_SLOT_BYTES;
    uint32_t base = 0x1000000 + i * 0x1000;
    slot[BPN_ACTIVE_OFFSET] = 1;
    word(slot + BPN_CONTEXT_OFFSET, base);
    word(clients[i] + BPN_CLIENT_OFFSET + BPN_CLIENT_RECORD_OFFSET, base + 0x400);
    word(records[i] + BPN_RECORD_REMOTE_OFFSET, base + 0x800);
    memcpy(remotes[i] + BPN_REMOTE_ADDRESS_OFFSET, address, 6);
    memcpy(slot + BPN_NAME_OFFSET, name, strlen(name) + 1);
}
int main(void) {
    const unsigned char target[] = {6, 5, 4, 3, 2, 1}, other[] = {7, 5, 4, 3, 2, 1};
    unsigned char out[BPN_NAME_MAX_BYTES], saved[BPN_NAME_STORAGE_BYTES];
    size_t n = 99;
    memset(out, 0x55, sizeof(out));
    assert(!bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    assert(n == 99 && out[0] == 0x55);
    peer(0, other, "Wrong phone");
    peer(2, target, "iPhone (\xd0\x9f\xd0\xb0\xd0\xb2\xd0\xb5\xd0\xbb)");
    assert(bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    assert(n == 19 && !memcmp(out, "iPhone (\xd0\x9f\xd0\xb0\xd0\xb2\xd0\xb5\xd0\xbb)", n));
    /* Opposite byte order and arbitrary/serial-like strings cannot match. */
    assert(!bpn_copy(read_memory, NULL, "060504030201", out, sizeof(out), &n));
    assert(!bpn_copy(read_memory, NULL, "serial", out, sizeof(out), &n));
    /* Like stock lookup, unrelated active slots without a live CM peer skip. */
    word(slots + BPN_CONTEXT_OFFSET, 0);
    assert(bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    word(slots + BPN_CONTEXT_OFFSET, 0x1000000);
    word(records[0] + BPN_RECORD_REMOTE_OFFSET, 0);
    assert(bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    changing = 1;
    name_reads = 0;
    assert(!bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    changing = 0;
    peer(3, target, "Conflicting cached name");
    assert(!bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    slots[3 * BPN_SLOT_BYTES + BPN_ACTIVE_OFFSET] = 0;
    unsigned char *name = slots + 2 * BPN_SLOT_BYTES + BPN_NAME_OFFSET;
    memcpy(saved, name, sizeof(saved));
    memset(name, 'A', BPN_NAME_STORAGE_BYTES);
    assert(!bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    name[BPN_NAME_MAX_BYTES] = 0;
    assert(bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    assert(n == BPN_NAME_MAX_BYTES);
    name[0] = 0xff;
    assert(!bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    memcpy(name, saved, sizeof(saved));
    word(clients[2] + BPN_CLIENT_OFFSET + BPN_CLIENT_RECORD_OFFSET, 0);
    word(clients[2] + BPN_FALLBACK_REMOTE_OFFSET, 0x1002800);
    assert(bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    name[0] = 0;
    assert(bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n) && !n);
    error_read = 1;
    assert(!bpn_copy(read_memory, NULL, "010203040506", out, sizeof(out), &n));
    puts(
        "BT Remote Name: exact MAC, endian, stable cache, Unicode and malformed-state checks PASS");
    return 0;
}
