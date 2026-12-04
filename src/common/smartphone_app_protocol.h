#ifndef CP_SMARTPHONE_APP_PROTOCOL_H
#define CP_SMARTPHONE_APP_PROTOCOL_H
/* Verified P5092 typed smartphone-app ABI. These namespaces are distinct from
 * SI controller core states, physical connectors and private IPC opcodes. */
/* Native UUID constructor fields, independently verified against P5092 ASI. */
#define CP_SMARTPHONE_SERVICE_FAMILY_FIELDS                                                        \
    0xeeae7562u, 0xdd13, 0x11e3, 0xb374, 0x00, 0x0c, 0x29, 0xa9, 0x78, 0xce
#define CP_SMARTPHONE_SERVICE_INTERFACE_FIELDS                                                     \
    0xcd4fd849u, 0xf4a9, 0x5dd8, 0xb299, 0x71, 0x11, 0xe7, 0xb7, 0xdd, 0x27
enum cp_smartphone_service_state {
    CP_SMARTPHONE_SERVICE_UNKNOWN = 0,
    CP_SMARTPHONE_SETUP_COMPLETED = 1,
    CP_SMARTPHONE_SETUP_FAILED = 2,
    CP_SMARTPHONE_STARTED = 3,
    CP_SMARTPHONE_TEARDOWN_COMPLETE = 4,
    CP_SMARTPHONE_STOPPED = 5,
    CP_SMARTPHONE_ERROR = 6,
    CP_SMARTPHONE_SERVICE_STATE_COUNT = 7
};
enum cp_smartphone_watchdog_state {
    CP_SMARTPHONE_WATCHDOG_UNKNOWN = 0,
    CP_SMARTPHONE_WATCHDOG_OK = 1,
    CP_SMARTPHONE_WATCHDOG_NOK = 2,
    CP_SMARTPHONE_WATCHDOG_NONE = 3,
    CP_SMARTPHONE_WATCHDOG_DECODER_NOK = 4
};
enum {
    CP_SMARTPHONE_SERVICE_INSTANCE = 2,
    /* Reply instance numbers are assigned by COMM, not fixed protocol IDs. */
    CP_SMARTPHONE_REPLY_METHOD_COUNT = 6,
    CP_SMARTPHONE_REPLY_VTABLE_COUNT = 10,
    CP_SMARTPHONE_REPLY_STATE_SLOT = 0,
    CP_SMARTPHONE_REPLY_METADATA_SLOT = 1,
    CP_SMARTPHONE_REPLY_WATCHDOG_SLOT = 2,
    CP_SMARTPHONE_REPLY_FLUSH_SLOT = 3,
    CP_SMARTPHONE_REPLY_TEARDOWN_SLOT = 4,
    CP_SMARTPHONE_REPLY_RESTART_SLOT = 5,
    CP_SMARTPHONE_LIFECYCLE_LISTENER_METHOD_COUNT = 4
};
#endif
