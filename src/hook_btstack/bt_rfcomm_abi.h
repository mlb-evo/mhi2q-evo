#ifndef BT_RFCOMM_ABI_H
#define BT_RFCOMM_ABI_H
/* Observed P5092 RFCOMM callback layout; literal vectors remain in host tests. */
enum {
    RF_SDK_OPEN_PENDING = 2,
    /* SDK status, not errno: also returned by lower open/connect failures. */
    RF_SDK_OPEN_REJECTED = 19,
    RF_NATIVE_CHANNEL_BYTES = 0x200,
    RF_NATIVE_PACKET_BYTES = 0x100,
    RF_EVENT_OPEN = 2,
    RF_EVENT_CLOSED = 4,
    RF_EVENT_DATA = 5,
    RF_EVENT_SENT = 6,
    RF_EVENT_STATUS_OFFSET = 2,
    RF_EVENT_CLOSE_REASON_OFFSET = 4,
    RF_EVENT_DATA_LENGTH_OFFSET = 8,
    RF_EVENT_POINTER_OFFSET = 0xc,
    RF_PACKET_CHANNEL_OFFSET = 0x14,
    RF_CHANNEL_STATE_OFFSET = 0x5c,
    RF_CHANNEL_FLAGS_OFFSET = 0x60,
    RF_CHANNEL_TX_QUEUE_OFFSET = 0x64,
    /* Stock cleanup defers while this uint16 is nonzero. No credit semantics
     * are inferred; report its literal offset/value only. */
    RF_CHANNEL_TX_RAW_A8_OFFSET = 0xa8,
    RF_CHANNEL_OPEN = 1,
    RF_CHANNEL_CLOSING = 2,
    RF_LINK_CONNECTED = 1,
    RF_RECEIVE_MAX_BYTES = 512,
    RF_CREDIT_MAX = 255
};
#endif
