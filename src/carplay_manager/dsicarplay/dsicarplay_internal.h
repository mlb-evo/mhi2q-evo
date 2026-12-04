#ifndef DSICARPLAY_INTERNAL_H
#define DSICARPLAY_INTERNAL_H
#include "dsicarplay_provider.h"
#include "../vehicle_provider.h"
#include <pthread.h>
#define WD_CRC32_POLYNOMIAL 0xedb88320u
#define WD_CLIENT_LIMIT 8u
#define WD_AGENT_BYTES 4096u
#define WD_START_TIMEOUT_SECONDS 5u
#define WD_MAX_NOTIFY_ID 12u
#define WD_NOTIFY_MASK 0x17fcu
/* Explicit replacement for the absent dio_manager COMM agent. The executable
 * and provider remain owned by wireless_receiver; stock config stays unchanged. */
#define WD_AGENT_NAME "dio_manager"
#define WD_DIO_ENDPOINT "/dev/eso/dio_manager"
#define WD_SERVICE_INSTANCE 0u
#define WD_SERVICE_FAMILY_FIELDS                                                                   \
    0xb60ff3e0u, 0xc276, 0x5843, 0x8023, 0x5a, 0xba, 0x5e, 0x2a, 0xc1, 0x50
#define WD_SERVICE_INTERFACE_FIELDS                                                                \
    0x44e3fa4cu, 0x73e2, 0x5fd1, 0xa140, 0x72, 0x52, 0x98, 0x10, 0x1c, 0x75
#define WD_SERVICE_NAME "dsi.carplay.DSICarplay"
#define WD_NODE_NAME "mmx"
#define WD_NODE_BYTES 3u
#define WD_FRAMEWORK_ENV "IPL_CONFIG_FILE_FRAMEWORK"
#define WD_START_STARTED 0
#define WD_START_FAILED 1
#define WD_LIFECYCLE_INITIAL 0
#define WD_LIFECYCLE_ALIVE 1
#define WD_STYLE_TYPED 0u
#define WD_VTABLE_PREFIX 2u
#define WD_REG_LIFECYCLE_WORDS 10u
#define WD_TRACKED_REFERENCES 2u
#define WD_TYPED_POINTER_OFFSET 0x4cu
#define WD_SHARED_TEXT_ENCODING 3u
#define WD_TYPED_SLOTS 22u
#define WD_NOTIFY_ARRAY_SLOT 13u
#define WD_NOTIFY_SINGLE_SLOT 14u
#define WD_NOTIFY_ALL_SLOT 15u
#define WD_CLEAR_ARRAY_SLOT 16u
#define WD_CLEAR_ALL_SLOT 17u
#define WD_CLEAR_SINGLE_SLOT 18u
#define WD_CONNECT_SLOT 20u
#define WD_DISCONNECT_SLOT 21u
#define WD_MODE_SLOT 5u
/* Untyped/unimplemented adapter slots: retain verified ABI indices rather than
 * guessing their RPC names or wire method numbers. */
enum {
    WD_UNSUPPORTED_SLOT_2 = 2,
    WD_UNSUPPORTED_SLOT_4 = 4,
    WD_UNSUPPORTED_SLOT_7 = 7,
    WD_UNSUPPORTED_SLOT_19 = 19
};
#define WD_FAILURE_TEXT_BYTES 128u
/* Stock reverse-call lookup: tracked[(style + 0x12)] at dio 0x1817c0.
 * ProxyTracked virtual +0x14 is waitUntilAlive, not an interface getter. */
#define WD_PROXY_STYLE_OFFSET 0x4u
#define WD_PROXY_IMPLEMENTATIONS_OFFSET 0x48u
#define WD_PROXY_IMPLEMENTATION_COUNT 2u
#define WD_FACTORY_GET_AO_SLOT 4u
#define WD_RESOURCE_WORDS 2u
#define WD_APP_WORDS 3u
#define WD_REPLY_CALLS_SLOT 4u
#define WD_REPLY_TELEPHONY_SLOT 5u
#define WD_REPLY_TRACK_SLOT 6u
#define WD_REPLY_PLAYBACK_SLOT 7u
#define WD_REPLY_POSITION_SLOT 8u
#define WD_REPLY_COVERART_SLOT 9u
#define WD_COVERART_PATH_BYTES 256u
#define WD_PHONE_QUEUE_CAPACITY 16u
#define WD_DSI_RETRY_MS 1000u
#define WD_DSI_DRAIN_MS 1000u
#define WD_REPLY_MODE_SLOT 0u
#define WD_REPLY_RESPONSE_SLOT 1u
#define WD_REPLY_TEXT_INPUT_SLOT 10u
#define WD_REPLY_AUDIO_SLOT 14u
#define WD_REPLY_EXCEPTION_SLOT 15u
struct wd_shared {
    void *control, *pointer, *owner;
};
/* P5092 SharedPtr array: elements are individually owned SharedPtrs. */
struct wd_array {
    unsigned count;
    struct wd_shared *items;
};
/* Response types differ from ResourceRequest/AppStateRequest. All fields are int32. */
struct wd_mode_resource {
    int id, owner;
};
struct wd_mode_app {
    int id, owner, speech;
};
struct wd_uuid {
    unsigned words[5];
};
struct wd_instance {
    struct wd_uuid key;
    unsigned index;
};
struct wd_proxy {
    void **vtable;
    void *tracked;
    void **lifecycle;
};
struct wd_svc {
    unsigned lifecycle[7];
    struct wd_instance instance;
    struct wd_uuid *interface_key;
    const char *name;
    unsigned style, references;
    void *core, *implementation;
    struct wd_shared factory;
    struct wd_uuid owned_key;
};
typedef char wd_error_mask_width[(WD_ERROR_COUNT <= 32) ? 1 : -1];
struct wd_phone_call_snapshot {
    struct iap2_phone_calls calls;
    uint64_t revision;
};
/* P5092 DSI enums, independent of iAP2 wire values. */
enum { WD_CALL_DISCONNECTED = 0, WD_CALL_ACTIVE = 1, WD_CALL_HELD = 2, WD_CALL_CONNECTING = 3 };
enum { WD_CALL_INCOMING = 0, WD_CALL_OUTGOING = 1, WD_CALL_UNKNOWN = 2 };
struct wd_client {
    struct wd_proxy proxy;
    unsigned id, notifications, confirm, changed, response, audio_changed;
    uint64_t now_playing_revision[IAP2_NP_ATTRIBUTE_COUNT], now_playing_retry_after;
    unsigned now_playing_position_changed;
    uint64_t coverart_revision, coverart_retry_after;
    uint64_t text_input_revision, text_input_retry_after;
    uint64_t phone_revision, phone_retry_after;
    struct wd_phone_call_snapshot call_queue[WD_PHONE_QUEUE_CAPACITY];
    unsigned call_head, call_count, phone_subscription;

    /* Observed HMI acknowledgement only; not evidence of an audio SETUP or sink. */
    int audio_ack_received, audio_ack_type;
    /* A retired type-only transaction cannot safely be reused on this proxy. */
    unsigned media_retired;
    /* Pressed buttons whose release has a reserved queue slot (bit = button). */
    unsigned button_releases;
    unsigned siri_release;
    unsigned error[DM_COMMAND_COUNT + 1];
    /* One pending reply per reason: distinct errors cannot overwrite each other.
     * Repeated identical reasons coalesce here; each occurrence is still logged. */
    struct {
        unsigned cseq;
        int request_type;
        int detail;
    } failures[DM_COMMAND_COUNT + 1][WD_ERROR_COUNT];
};
struct wd_audio_transaction {
    unsigned capture_paused;
    uint64_t generation, stream, deadline;
    unsigned client, pending, prepared, published, acknowledged, granted, failed, dispatching,
        dispatch_ack, focus_lost;
    int audio_type;
};
struct dsicarplay_provider {
    struct cm_vehicle_provider vehicle;
    uint64_t vehicle_warning_epoch, vehicle_warning_refresh_at;
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_t thread;
    int wake[2], active, ready, stopping, thread_started, native_started, native_failed;
    struct dsicarplay_extension extension;
    unsigned extension_started, extension_withdrawn, extension_detached, retain_native;
    uint64_t generation;
    uint64_t phone_epoch;
    unsigned phone_open;
    struct iap2_phone_state phone;
    struct iap2_now_playing_state now_playing;
    struct {
        uint64_t revision;
        uint32_t id;
        unsigned valid;
        char path[WD_COVERART_PATH_BYTES];
    } coverart;

    struct {
        uint64_t revision;
        int state, valid;
    } text_input;
    struct dm_request queue[DM_QUEUE_CAPACITY];
    unsigned head, count, next_client;
    uint64_t input_focus_generation;
    unsigned host_button_releases;
    unsigned host_siri_release;
    struct dm_state state;
    int valid, input_failed;
    struct wd_audio_transaction media, microphone, alert, telephony;
    struct dm_configuration configuration;
    uint64_t configuration_generation;
    uint64_t attempt_generation, configuration_attempt;
    unsigned attempt_bound, attempt_open, configuration_client;
    enum wd_error startup_error;
    const char *framework;
    void *native;
    struct wd_client clients[WD_CLIENT_LIMIT];
};
/* Caller holds model mutex. Dispatch completion commits only an unchanged
 * epoch/client/revision and successful native dispatch. */
void dsicarplay_phone_reset_locked(struct dsicarplay_provider *);
void dsicarplay_phone_subscribe_locked(struct dsicarplay_provider *, struct wd_client *,
                                       unsigned id);
int dsicarplay_text_input_pending_locked(const struct dsicarplay_provider *,
                                         const struct wd_client *);
int dsicarplay_coverart_pending_locked(const struct dsicarplay_provider *,
                                       const struct wd_client *);
int dsicarplay_now_playing_pending_locked(const struct dsicarplay_provider *,
                                          const struct wd_client *);
int dsicarplay_phone_pending_locked(const struct dsicarplay_provider *, const struct wd_client *);
int dsicarplay_call_status(unsigned);
int dsicarplay_call_direction(unsigned);
int dsicarplay_copy_array(const struct wd_shared *, void *, unsigned *, unsigned, size_t);
int dsicarplay_audio_ack(struct dsicarplay_provider *, unsigned client, int audio_type);
/* Caller holds the model mutex. */
struct wd_audio_transaction *dsicarplay_audio_transaction(struct dsicarplay_provider *);
int dsicarplay_media_publication_ready(struct dsicarplay_provider *d, struct wd_client *c,
                                       uint64_t now);
int dsicarplay_media_dispatch_begin(struct dsicarplay_provider *d, struct wd_client *c,
                                    uint64_t now);
int dsicarplay_audio_publication_validity(struct wd_client *, int negotiated);
void dsicarplay_signal(struct dsicarplay_provider *);
void *dsicarplay_native_worker(void *);
/* Coordinator-only lifecycle steps. Agent readiness comes from native start
 * event; finish is called only after the owning Agent shutdown has returned. */
int dsicarplay_extension_attach(struct dsicarplay_provider *, void *agent);
void dsicarplay_extension_withdraw(struct dsicarplay_provider *);
int dsicarplay_extension_finish(struct dsicarplay_provider *);
#endif
