#ifndef BT_REMOTE_NAME_H
#define BT_REMOTE_NAME_H
#include "../common/carplay_control_target.h"
#include "../common/utf8.h"
#include <stdint.h>
#include <string.h>
/* P5092 ME command ABI, independently checked against pinned stock instructions.
 * These are command/result offsets, never BtRemoteDevice offsets. */
enum {
    BRN_REQUEST_ADDRESS = 0x1dd818,
    BRN_COMMAND_BYTES = 0x40,
    BRN_CALLBACK_OFFSET = 0x1c,
    BRN_ADDRESS_OFFSET = 0x20,
    BRN_NAME_LENGTH_OFFSET = 0x28,
    BRN_NAME_POINTER_OFFSET = 0x2c,
    BRN_EVENT_COMMAND_OFFSET = 8,
    BRN_EVENT_BYTES = BRN_EVENT_COMMAND_OFFSET + sizeof(uint32_t),
    BRN_EVENT_COMPLETE = 0x1e,
    BRN_STATUS_SUCCESS = 0,
    BRN_SUBMIT_PENDING = 2,
    BRN_NAME_MAX_BYTES = 255,
    BRN_MIN_POINTER = 0x10000,
    BRN_HEX_RADIX = 16,
    BRN_HEX_DIGITS = 2,
    BRN_HEX_LETTER_OFFSET = 10,
    /* Local bounded request policy; unrelated to SI's service startup budget. */
    BRN_REQUEST_TIMEOUT_MS = 5000
};
enum brn_state { BRN_IDLE, BRN_PENDING, BRN_READY, BRN_FAILED, BRN_RETIRED };
struct brn_request {
    uint32_t command[BRN_COMMAND_BYTES / sizeof(uint32_t)];
    enum brn_state state;
    char phone[WCC_ID_HEX_BYTES + 1];
    unsigned char address[WCC_ID_BYTES];
    unsigned char name[BRN_NAME_MAX_BYTES];
    size_t size;
};
typedef int (*brn_read_fn)(void *, uint32_t, void *, size_t);
static inline int brn_prepare(struct brn_request *r, const char *phone, uint32_t callback) {
    char normalized[WCC_ID_HEX_BYTES + 1];
    unsigned char *command = (unsigned char *)r->command;
    unsigned i, j;
    if (r->state != BRN_IDLE || !callback || !phone || strlen(phone) != WCC_ID_HEX_BYTES ||
        !wcc_normalize_id((const unsigned char *)phone, WCC_ID_HEX_BYTES, normalized) ||
        strcmp(normalized, phone))
        return 0;
    memset(r->command, 0, sizeof(r->command));
    memcpy(command + BRN_CALLBACK_OFFSET, &callback, sizeof(callback));
    memcpy(r->phone, phone, sizeof(r->phone));
    for (i = 0; i < WCC_ID_BYTES; i++) {
        unsigned value = 0;
        for (j = 0; j < BRN_HEX_DIGITS; j++) {
            unsigned c = (unsigned char)phone[(WCC_ID_BYTES - 1 - i) * BRN_HEX_DIGITS + j];
            value = value * BRN_HEX_RADIX + (c <= '9' ? c - '0' : c - 'A' + BRN_HEX_LETTER_OFFSET);
        }
        command[BRN_ADDRESS_OFFSET + i] = (unsigned char)value;
    }
    memcpy(r->address, command + BRN_ADDRESS_OFFSET, sizeof(r->address));
    r->state = BRN_PENDING;
    return 1;
}
/* Borrowed event and result are copied during completion. Wrong/late callbacks
 * cannot mutate state. A malformed matching completion fails the request. */
static inline void brn_complete(struct brn_request *r, uint32_t command_address,
                                const unsigned char *event, brn_read_fn read, void *context) {
    uint32_t completed, pointer;
    unsigned char *command = (unsigned char *)r->command;
    unsigned char name[BRN_NAME_MAX_BYTES];
    size_t n;
    if (!event || r->state != BRN_PENDING || event[0] != BRN_EVENT_COMPLETE)
        return;
    memcpy(&completed, event + BRN_EVENT_COMMAND_OFFSET, sizeof(completed));
    if (completed != command_address)
        return;
    n = command[BRN_NAME_LENGTH_OFFSET];
    memcpy(&pointer, command + BRN_NAME_POINTER_OFFSET, sizeof(pointer));
    if (memcmp(command + BRN_ADDRESS_OFFSET, r->address, sizeof(r->address)) ||
        event[1] != BRN_STATUS_SUCCESS ||
        (n && (!read || pointer < BRN_MIN_POINTER || pointer > UINT32_MAX - n ||
               !read(context, pointer, name, n))) ||
        memchr(name, 0, n) || !wcp_utf8_valid(name, n)) {
        r->state = BRN_FAILED;
        return;
    }
    memcpy(r->name, name, n);
    r->size = n;
    r->state = BRN_READY;
}
#endif
