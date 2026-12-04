#ifndef BT_PEER_NAME_H
#define BT_PEER_NAME_H
#include "../../src/common/carplay_control_target.h"
#include "../../src/common/utf8.h"
#include <stdint.h>
#include <string.h>

/* Historical P5092 BtQueryDeviceInformation cache reader, retained only for
 * offline research and synthetic memory fixtures; not linked into the BT hook.
 * These are firmware-layout offsets, not iAP2 fields. The modeled caller holds
 * the SDK mutex; copied data is rechecked before leaving that scope. */
enum {
    BPN_CACHE_ADDRESS = 0x2c8238,
    BPN_CACHE_SLOTS = 4,
    BPN_SLOT_BYTES = 0x4c8,
    BPN_ACTIVE_OFFSET = 4,
    BPN_CONTEXT_OFFSET = 0xc,
    BPN_CLIENT_OFFSET = 0x26c,
    BPN_CLIENT_RECORD_OFFSET = 0xc,
    BPN_RECORD_REMOTE_OFFSET = 0x2c,
    BPN_FALLBACK_REMOTE_OFFSET = 0x280,
    BPN_REMOTE_ADDRESS_OFFSET = 0x13,
    BPN_NAME_OFFSET = 0x3b,
    BPN_NAME_STORAGE_BYTES = 256,
    BPN_NAME_MAX_BYTES = BPN_NAME_STORAGE_BYTES - 1,
    BPN_MIN_POINTER = 0x10000,
    BPN_HEX_DIGITS_PER_BYTE = 2,
    BPN_HEX_RADIX = 16,
    BPN_HEX_LETTER_OFFSET = 10
};
typedef int (*bpn_read_fn)(void *, uint32_t, void *, size_t);
static inline int bpn_pointer(uint32_t p, size_t bytes) {
    return p >= BPN_MIN_POINTER && !(p & (sizeof(uint32_t) - 1)) && bytes <= UINT32_MAX - p;
}
static inline int bpn_remote(bpn_read_fn read, void *context, uint32_t client, uint32_t *remote) {
    uint32_t record;
    if (!bpn_pointer(client, BPN_FALLBACK_REMOTE_OFFSET + sizeof(uint32_t)) ||
        !read(context, client + BPN_CLIENT_OFFSET + BPN_CLIENT_RECORD_OFFSET, &record,
              sizeof(record))) {
        return 0;
    }
    if (record) {
        if (!bpn_pointer(record, BPN_RECORD_REMOTE_OFFSET + sizeof(uint32_t)) ||
            !read(context, record + BPN_RECORD_REMOTE_OFFSET, remote, sizeof(*remote))) {
            return 0;
        }
    } else {
        *remote = 0;
    }
    if (!*remote && !read(context, client + BPN_FALLBACK_REMOTE_OFFSET, remote, sizeof(*remote))) {
        return 0;
    }
    return !*remote || bpn_pointer(*remote, BPN_REMOTE_ADDRESS_OFFSET + WCC_ID_BYTES);
}
/* Returns only a stable exact-address name. No SDK calls, stored pointers,
 * name-based identity lookup, MAC/serial fallback, or writes to stock memory.
 * No match/unreadable/transient cache returns 0 without touching outputs. */
static inline int bpn_copy(bpn_read_fn read, void *context, const char *phone, unsigned char *out,
                           size_t capacity, size_t *size) {
    unsigned char expected[WCC_ID_BYTES], selected[BPN_NAME_STORAGE_BYTES];
    size_t selected_size = 0;
    unsigned i, matches = 0;
    char normalized[WCC_ID_HEX_BYTES + 1];
    if (!read || !phone || !out || !size || strlen(phone) != WCC_ID_HEX_BYTES ||
        !wcc_normalize_id((const unsigned char *)phone, WCC_ID_HEX_BYTES, normalized) ||
        strcmp(phone, normalized)) {
        return 0;
    }
    /* Stock 0x159488..0x159544 constructs numeric BD_ADDR from SDK bytes
     * little-endian, unlike the normalized high-byte-first iAP2 MAC text. */
    for (i = 0; i < WCC_ID_BYTES; i++) {
        unsigned j, value = 0;
        for (j = 0; j < BPN_HEX_DIGITS_PER_BYTE; j++) {
            unsigned c = (unsigned char)phone[(WCC_ID_BYTES - 1 - i) * BPN_HEX_DIGITS_PER_BYTE + j];
            value = value * BPN_HEX_RADIX + (c <= '9' ? c - '0' : c - 'A' + BPN_HEX_LETTER_OFFSET);
        }
        expected[i] = (unsigned char)value;
    }
    for (i = 0; i < BPN_CACHE_SLOTS; i++) {
        uint32_t slot = BPN_CACHE_ADDRESS + i * BPN_SLOT_BYTES, client, remote, again;
        unsigned char active, address[WCC_ID_BYTES], name[BPN_NAME_STORAGE_BYTES],
            recheck[BPN_NAME_STORAGE_BYTES];
        unsigned char *end;
        size_t n;
        if (!read(context, slot + BPN_ACTIVE_OFFSET, &active, sizeof(active))) {
            return 0;
        }
        if (!active) {
            continue;
        }
        if (!read(context, slot + BPN_CONTEXT_OFFSET, &client, sizeof(client))) {
            return 0;
        }
        if (!client) {
            continue;
        }
        if (!bpn_remote(read, context, client, &remote)) {
            return 0;
        }
        if (!remote) {
            continue;
        }
        if (!read(context, remote + BPN_REMOTE_ADDRESS_OFFSET, address, sizeof(address))) {
            return 0;
        }
        if (memcmp(expected, address, sizeof(expected))) {
            continue;
        }
        if (!read(context, slot + BPN_NAME_OFFSET, name, sizeof(name))) {
            return 0;
        }
        end = memchr(name, 0, sizeof(name));
        if (!end || (n = (size_t)(end - name)) > capacity || !wcp_utf8_valid(name, n)) {
            return 0;
        }
        if (!read(context, slot + BPN_NAME_OFFSET, recheck, sizeof(recheck)) ||
            memcmp(name, recheck, sizeof(name)) ||
            !read(context, slot + BPN_ACTIVE_OFFSET, &active, sizeof(active)) || !active ||
            !read(context, slot + BPN_CONTEXT_OFFSET, &again, sizeof(again)) || again != client ||
            !bpn_remote(read, context, client, &again) || again != remote ||
            !read(context, remote + BPN_REMOTE_ADDRESS_OFFSET, address, sizeof(address)) ||
            memcmp(expected, address, sizeof(expected))) {
            return 0;
        }
        if (matches && (selected_size != n || memcmp(selected, name, n))) {
            return 0;
        }
        memcpy(selected, name, n);
        selected_size = n;
        matches++;
    }
    if (!matches) {
        return 0;
    }
    memcpy(out, selected, selected_size);
    *size = selected_size;
    return 1;
}
#endif
