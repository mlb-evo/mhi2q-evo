#ifndef IAP2_FILE_TRANSFER_H
#define IAP2_FILE_TRANSFER_H
/* File-session payload: transfer ID, opcode, then bytes. Upstream receive
 * evidence: size-only Setup is valid; typed Setup optionally identifies artwork.
 * Active receiver replies follow Apple AIS R32 section 54.3.3: Setup -> Start,
 * processed data -> Success, storage/decode error -> Failure. */
enum {
    IAP2_LINK_SYN = 0x80,
    IAP2_LINK_ACK = 0x40,
    IAP2_LINK_RST = 0x10,
    IAP2_LINK_CONTROL_SESSION = 10,
    /* Locally allocated file-session ID; peers may offer another ID. */
    IAP2_LINK_LOCAL_FILE_SESSION = 11,
    IAP2_LINK_CONTROL_TYPE = 0,
    IAP2_LINK_FILE_TYPE = 1,
    IAP2_LINK_FILE_VERSION = 1,
    IAP2_LINK_SESSION_COUNT = 256,
    IAP2_LINK_SEQUENCE_MASK = 255,
    IAP2_LINK_SYNC_SESSION_OFFSET = 10,
    IAP2_LINK_SESSION_BYTES = 3,
    IAP2_LINK_TRAILER_BYTES = 1,
    IAP2_LINK_INITIAL_SEQUENCE = 99,
    IAP2_LINK_CONTROL_VERSION_1 = 1,
    IAP2_LINK_CONTROL_VERSION_2 = 2,
    IAP2_LINK_SYNC_VERSION = 1,
    IAP2_LINK_FLAGS_OFFSET = 4,
    IAP2_LINK_SEQUENCE_OFFSET = 5,
    IAP2_LINK_ACK_OFFSET = 6,
    IAP2_LINK_SESSION_OFFSET = 7,
    IAP2_LINK_SYNC_WINDOW_OFFSET = 1,
    IAP2_LINK_SYNC_LENGTH_OFFSET = 2,
    IAP2_LINK_SYNC_RETRANSMIT_OFFSET = 4,
    IAP2_LINK_SYNC_ACKTIME_OFFSET = 6,
    IAP2_LINK_SYNC_RETX_OFFSET = 8,
    IAP2_FILE_HEADER_BYTES = 2,
    IAP2_FILE_ID_OFFSET = 0,
    IAP2_FILE_OPCODE_OFFSET = 1,
    IAP2_FILE_SIZE_BYTES = 8,
    IAP2_FILE_TYPE_BYTES = 2,
    IAP2_FILE_ARTWORK = 2,
    IAP2_FILE_CONTINUE = 0,
    IAP2_FILE_LAST = 0x40,
    IAP2_FILE_FIRST = 0x80,
    IAP2_FILE_SINGLE = 0xc0,
    IAP2_FILE_START = 1,
    IAP2_FILE_CANCEL = 2,
    IAP2_FILE_SETUP = 4,
    IAP2_FILE_SUCCESS = 5,
    IAP2_FILE_FAILURE = 6
};
#endif
