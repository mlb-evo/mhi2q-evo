#ifndef CM_CARPLAY_BUS_PROTOCOL_H
#define CM_CARPLAY_BUS_PROTOCOL_H
/*
 * CPHB localhost bus to the Java lsd process (java_patch/.../bus/CarplayBus.java).
 * Java is the long-lived TCP server; carplay_manager is the only client and
 * publishes route guidance and phone snapshots. All multi-byte fields are big-endian:
 *
 *   0 u32 magic | 4 u32 sequence | 8 u16 type | 10 u8 flags | 11 u8 reserved(0)
 *   12 u32 payload length | 16 payload
 *
 * Keep these values identical to the CarplayBus constants.
 */
#define CPHB_HOST_ADDRESS "127.0.0.1"
#define CPHB_PORT 19810u
#define CPHB_MAGIC 0x43504842u /* "CPHB" */
#define CPHB_MAGIC_OFFSET 0u
#define CPHB_SEQUENCE_OFFSET 4u
#define CPHB_TYPE_OFFSET 8u
#define CPHB_FLAGS_OFFSET 10u
#define CPHB_RESERVED_OFFSET 11u
#define CPHB_LENGTH_OFFSET 12u
#define CPHB_HEADER_BYTES 16u
#define CPHB_PHONE_COMMAND_BYTES 2u
#define CPHB_PHONE_QUEUE_LIMIT 8u
#define CPHB_PHONE_COMMAND_LIFETIME_MS 1000u
#define CPHB_MAX_PAYLOAD_BYTES (128u * 1024u)

enum cphb_flag {
    CPHB_FLAG_STICKY = 0x01, /* latest value, replayed after (re)connect and SYNC_REQ */
    CPHB_FLAG_BINARY = 0x02,
    CPHB_FLAG_REPLAY = 0x04
};

enum cphb_type {
    CPHB_EVT_SYNC_BEGIN = 0x0002,
    CPHB_EVT_SYNC_END = 0x0003,
    CPHB_EVT_RGD_UPDATE = 0x0020, /* text key:type:value lines */
    /* Binary, sticky: u32 scene sequence + complete manager scene, sent on change. */
    CPHB_EVT_GUIDANCE_SCENE = 0x0021,
    /* Binary, not sticky: u32 sequence of the unchanged live scene (liveness). */
    CPHB_EVT_GUIDANCE_ALIVE = 0x0022,
    CPHB_EVT_TEL_LISTS = 0x0040,
    CPHB_EVT_TEL_COMM = 0x0041,
    CPHB_EVT_PLAYBACK = 0x0050,
    CPHB_CMD_PLAYBACK_REPLY = 0x0118,
    CPHB_CMD_PLAYBACK_EVENT = 0x0119,
    CPHB_CMD_TEL = 0x0117,
    CPHB_CMD_SYNC_REQ = 0x0100
};

/* Guidance scene/alive payload layout (big-endian). Sequence 0 is never used. */
enum {
    CPHB_GUIDANCE_SEQUENCE_OFFSET = 0,
    CPHB_GUIDANCE_SEQUENCE_BYTES = 4,
    CPHB_GUIDANCE_SCENE_OFFSET = CPHB_GUIDANCE_SEQUENCE_OFFSET + CPHB_GUIDANCE_SEQUENCE_BYTES,
    CPHB_GUIDANCE_ALIVE_BYTES = CPHB_GUIDANCE_SEQUENCE_BYTES
};
#endif
