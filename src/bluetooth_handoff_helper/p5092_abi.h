#ifndef P5092_HANDOFF_ABI_H
#define P5092_HANDOFF_ABI_H
/* Pinned P5092 native C++ layout, not a portable COMM API. */
#include <stdint.h>
enum {
    PH_MODE_NOTHING = 0,
    PH_MODE_CARPLAY = 2,
    /* updateSpiBtState reply enum, distinct from updateSmartphoneMode. */
    PH_BT_UNKNOWN = 0,
    PH_BT_ACTIVE = 1,
    PH_BT_NOT_READY = 2,
    PH_BT_NOT_ACTIVE = 3,
    PH_BT_NOT_AVAILABLE_CODING = 4,
    PH_BT_NOT_AVAILABLE_ADAPTATION = 5,
    PH_BT_NOT_AVAILABLE_FEC = 6,
    PH_BT_NOT_AVAILABLE_ERROR = 7,
    PH_STYLE_TYPED = 0,
    PH_LIFECYCLE_INITIAL = 0,
    PH_LIFECYCLE_ALIVE = 1,
    PH_STRING_ENCODING_SELECTOR = 3,
    PH_SERVICE_INSTANCE = 2,
    PH_REPLY_INSTANCE = 0,
    PH_REPLY_CLIENT_CONNECTED_SLOT = 6,
    PH_REPLY_CLIENT_DISCONNECTED_SLOT = 7,
    PH_REPLY_VTABLE_SLOTS = 8,
    PH_AGENT_STORAGE_BYTES = 4096,
    /* Saved P5092 ARM layouts; these are native ABI offsets, not wire fields. */
    PH_ERROR_STORAGE_BYTES = 0x918,
    PH_ERROR_CHAIN_LIMIT = 8,
    PH_ERROR_ID_OFFSET = 0x4,
    PH_ERROR_FILE_OFFSET = 0x8,
    PH_ERROR_REASON_OFFSET = 0x10,
    PH_ERROR_LINE_OFFSET = 0xc,
    PH_ERROR_NEXT_OFFSET = 0x11c,
    PH_AGENT_ID_OFFSET = 0x10,
    PH_AGENT_ID_PENDING_MASK = 0x8000,
    PH_AGENT_TRANSPORT_CONFIG_OFFSET = 0x110,
    PH_AGENT_TRANSPORT_SETUP_OFFSET = 0x111,
    PH_AGENT_START_LATCH_OFFSET = 0x112,
    PH_AGENT_DYNAMIC_ID_OFFSET = 0x2c0,
    PH_AGENT_BROKER_ID_OFFSET = 0x284,
    PH_START_EVENT_STARTED = 0,
    PH_START_EVENT_FAILED = 1,
    PH_NATIVE_TEXT_LIMIT = 256,
    PH_SVC_STORAGE_BYTES = 0x6c,
    PH_PROXY_TYPED_INTERFACE_OFFSET = 0x4c,
    PH_TRACKED_SENTINEL_REFERENCES = 1,
    PH_TRACKED_OWNED_REFERENCES = PH_TRACKED_SENTINEL_REFERENCES + 1,
    PH_START_TIMEOUT_SECONDS = 3,
    PH_CONNECT_TIMEOUT_SECONDS = 15,
    PH_RESTORE_TIMEOUT_SECONDS = 5,
    PH_MAC_LENGTH = 17,
    PH_UUID_STORAGE_WORDS = 5,
    PH_LIFECYCLE_STORAGE_WORDS = 7,
    PH_VTABLE_PREFIX_WORDS = 2,
    PH_REG_LIFECYCLE_VTABLE_WORDS = 10,
    PH_PROXY_FACTORY_ENTRY = 0x2498,
    PH_UPDATE_MODE_ENTRY = 0x9d30
};
#define PH_PROXY_LIBRARY_PATH "/eso/lib/factories/libasimmxconnectivity_bluetoothproxy.so"
#define PH_PROXY_LIBRARY_BYTES 77360u
#define PH_PROXY_LIBRARY_CRC32 0xf6cb7fb6u
#define PH_LOCK_PATH "/tmp/wcp-bt-handoff.lock"
#define PH_INAME "asi.connectivity.bluetooth.BluetoothSmartphoneIntegration"
#define PH_FRAMEWORK_SIZE 25362u
#define PH_FRAMEWORK_CRC32 0x2a83124cu
#define PH_AGENT_NAME "wireless_handoff"
struct ph_uuid_fields {
    uint32_t a;
    unsigned b, c, d, e, f, g, h, i, j;
};
static const struct ph_uuid_fields ph_service_key = {0xabec271c, 0x8352, 0x4a6b, 0xa4a5, 0xa3,
                                                     0x6d,       0xfd,   0x6f,   0x8f,   0x02};
static const struct ph_uuid_fields ph_service_interface_key = {
    0x63fedff0, 0xa108, 0x5360, 0xbab1, 0x6c, 0xc1, 0x45, 0x6a, 0x6d, 0x8f};
static const struct ph_uuid_fields ph_reply_key = {0xe89f426d, 0xdf36, 0x46c9, 0xb54d, 0x71,
                                                   0x25,       0x27,   0xc0,   0x30,   0x9a};
static const struct ph_uuid_fields ph_reply_interface_key = {
    0xfa60e661, 0xb204, 0x58e6, 0x937d, 0x48, 0x4b, 0x8a, 0x10, 0xb0, 0xe4};
struct ph_uuid {
    uint32_t words[PH_UUID_STORAGE_WORDS];
};
struct ph_instance {
    struct ph_uuid key;
    uint32_t index;
};
struct ph_shared {
    void *control, *pointer, *owner;
};
struct ph_identity {
    struct ph_instance *instance;
    struct ph_uuid *interface_key;
    const char *name;
};
struct ph_svc {
    uint32_t lifecycle[PH_LIFECYCLE_STORAGE_WORDS];
    struct ph_instance instance;
    struct ph_uuid *interface_key;
    const char *name;
    uint32_t style, references;
    void *core, *implementation;
    struct ph_shared factory;
    struct ph_uuid owned_key;
};
struct ph_registration {
    void *vtable;
    struct ph_svc *tracked;
    void *lifecycle_vtable;
};
struct ph_proxy {
    void *vtable;
    void *tracked;
    void *lifecycle_vtable;
};
/* ProxyTracked::update stores the typed interface in +0x4c when alive. */
struct ph_proxy_tracked {
    void *vtable;
    uint32_t state;
    unsigned char reserved[PH_PROXY_TYPED_INTERFACE_OFFSET - 2 * sizeof(uint32_t)];
    void *interface_pointer;
};
struct ph_string {
    uint32_t capacity, length;
    const char *pointer;
};
struct ph_array {
    uint32_t count;
    struct ph_shared *elements;
};
#endif
