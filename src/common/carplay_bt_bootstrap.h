#ifndef CP_BT_BOOTSTRAP_H
#define CP_BT_BOOTSTRAP_H
#include <stddef.h>
#include <stdint.h>
/* Private BT/SI bootstrap and listener status. BT offers carry no claimed
 * owner PID, native pointer or pairing secret. Kernel peer identity is separate.
 * All integers big endian; exact serial bytes exclude the iAP2 terminator. */
#define CP_BT_SOCKET_PATH "/tmp/carplay-bt-bootstrap.sock"
#define CP_BT_MAGIC "CBT1"
enum {
    CP_BT_OCTET_BITS = 8,
    CP_BT_U16_BYTES = 2,
    CP_BT_COUNTER_BYTES = 8,
    CP_BT_MAGIC_BYTES = 4,
    /* Version 2 removed the version 1 flags field: every offer is an
     * SI-owned session with main+cluster video and BT handoff. */
    CP_BT_VERSION = 2,
    CP_BT_VERSION_OFFSET = CP_BT_MAGIC_BYTES,
    CP_BT_OPCODE_OFFSET = CP_BT_VERSION_OFFSET + 1,
    CP_BT_GENERATION_OFFSET = CP_BT_OPCODE_OFFSET + 1,
    CP_BT_SEQUENCE_OFFSET = CP_BT_GENERATION_OFFSET + CP_BT_COUNTER_BYTES,
    CP_BT_SERIAL_LENGTH_OFFSET = CP_BT_SEQUENCE_OFFSET + CP_BT_COUNTER_BYTES,
    CP_BT_NAME_LENGTH_OFFSET = CP_BT_SERIAL_LENGTH_OFFSET + CP_BT_U16_BYTES,
    CP_BT_HEADER_BYTES = CP_BT_NAME_LENGTH_OFFSET + CP_BT_U16_BYTES,
    CP_BT_TOKEN_BYTES = 32,
    CP_BT_IP_BYTES = 4,
    CP_BT_MAC_BYTES = 6,
    CP_BT_PID_BYTES = 4,
    CP_BT_PUBLIC_KEY_BYTES = 32,
    CP_BT_PORT_MAX = 65535,
    CP_BT_LISTENER_PID_OFFSET = CP_BT_HEADER_BYTES,
    CP_BT_LISTENER_LAUNCH_OFFSET = CP_BT_LISTENER_PID_OFFSET + CP_BT_PID_BYTES,
    CP_BT_LISTENER_PORT_OFFSET = CP_BT_LISTENER_LAUNCH_OFFSET + CP_BT_COUNTER_BYTES,
    CP_BT_LISTENER_KEY_OFFSET = CP_BT_LISTENER_PORT_OFFSET + CP_BT_U16_BYTES,
    CP_BT_LISTENER_WIRE_BYTES = CP_BT_LISTENER_KEY_OFFSET + CP_BT_PUBLIC_KEY_BYTES,
    CP_BT_TOKEN_OFFSET = CP_BT_HEADER_BYTES,
    CP_BT_IP_OFFSET = CP_BT_TOKEN_OFFSET + CP_BT_TOKEN_BYTES,
    CP_BT_DEVICE_OFFSET = CP_BT_IP_OFFSET + CP_BT_IP_BYTES,
    CP_BT_ADDRESS_OFFSET = CP_BT_DEVICE_OFFSET + CP_BT_MAC_BYTES,
    CP_BT_SERIAL_OFFSET = CP_BT_ADDRESS_OFFSET + CP_BT_MAC_BYTES,
    CP_BT_SERIAL_MAX_BYTES = 255,
    CP_BT_NAME_MAX_BYTES = 255,
    CP_BT_FRAME_MAX_BYTES = CP_BT_SERIAL_OFFSET + CP_BT_SERIAL_MAX_BYTES + CP_BT_NAME_MAX_BYTES
};
enum cp_bt_opcode {
    CP_BT_OFFER = 1,
    CP_BT_HEARTBEAT = 2,
    CP_BT_ACCEPTED = 3,
    CP_BT_LISTENING = 4,
    CP_BT_WITHDRAWN = 5
};
/* SI-attested manager endpoint, not a BT-claimed owner PID. Only these private
 * status messages carry a manager PID. No pairing private/secret key. */
struct cp_bt_listener {
    uint32_t pid;
    uint64_t launch;
    unsigned port;
    unsigned char public_key[CP_BT_PUBLIC_KEY_BYTES];
};
int cp_bt_listener_valid(const struct cp_bt_listener *, unsigned ready);
int cp_bt_listener_same(const struct cp_bt_listener *, const struct cp_bt_listener *);
/* Reject stale launch/PID and endpoint mutation. WITHDRAWN is terminal for a
 * launch; a later LISTENING requires a greater launch even on the same BT link. */
int cp_bt_listener_transition(const struct cp_bt_listener *, unsigned previous_ready,
                              const struct cp_bt_listener *, unsigned next_ready);
/* An offer always grants SI launch authority (never media readiness): the
 * publisher does not spawn or own a receiver for this generation. */
struct cp_bt_bootstrap {
    unsigned char token[CP_BT_TOKEN_BYTES], ip[CP_BT_IP_BYTES];
    unsigned char device[CP_BT_MAC_BYTES], address[CP_BT_MAC_BYTES];
    size_t serial_size, name_size;
    unsigned char serial[CP_BT_SERIAL_MAX_BYTES], name[CP_BT_NAME_MAX_BYTES];
};
struct cp_bt_message {
    enum cp_bt_opcode opcode;
    uint64_t generation, sequence;
    struct cp_bt_bootstrap bootstrap; /* OFFER only. */
    struct cp_bt_listener listener;   /* LISTENING/WITHDRAWN only. */
};
enum cp_bt_decode { CP_BT_INVALID = -1, CP_BT_INCOMPLETE = 0, CP_BT_COMPLETE = 1 };
int cp_bt_bootstrap_valid(const struct cp_bt_bootstrap *);
size_t cp_bt_encode(const struct cp_bt_message *, unsigned char *, size_t capacity);
/* Stream decoder: consumes one frame. Failure/incomplete preserve both outputs. */
int cp_bt_decode(const unsigned char *, size_t, struct cp_bt_message *, size_t *consumed);
#endif
