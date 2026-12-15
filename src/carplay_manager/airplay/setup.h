#ifndef AIRPLAY_SETUP_H
#define AIRPLAY_SETUP_H
#include "plist.h"
#include "../../common/airplay/stream.h"
#include "../../common/wireless_audio/audio_ipc.h"

/* Additional SETUP metadata, not storage limits or transport admission rules. */
#define AP_SETUP_SAMPLE_RATE "sampleRate"
#define AP_SETUP_SAMPLES_PER_FRAME "samplesPerFrame"
#define AP_SETUP_FRAMES_PER_PACKET "framesPerPacket"
/* Internal lexical selectors, not numeric values transmitted on the wire. */
enum ap_setup_role {
    AP_SETUP_ROLE_ABSENT,
    AP_SETUP_ROLE_INVALID,
    AP_SETUP_ROLE_UNKNOWN,
    AP_SETUP_ROLE_COMPATIBILITY,
    AP_SETUP_ROLE_DEFAULT,
    AP_SETUP_ROLE_ALERT,
    AP_SETUP_ROLE_MEDIA,
    AP_SETUP_ROLE_TELEPHONY,
    AP_SETUP_ROLE_SPEECH_RECOGNITION,
    AP_SETUP_ROLE_SPEECH
};
/* Omitted audioType uses the same instance key as explicit default. */
static inline enum ap_setup_role ap_setup_normalized_role(enum ap_setup_role role) {
    return role == AP_SETUP_ROLE_ABSENT ? AP_SETUP_ROLE_DEFAULT : role;
}
struct ap_setup_number {
    uint64_t value;
    unsigned present, valid, integer;
};
/* Borrowed bytes/entry references remain valid only while the input view does.
 * valid preserves bp_uint coercion; integer additionally excludes booleans.
 * Parsing never allocates resources, reserves identities or emits diagnostics. */
struct ap_setup_descriptor {
    unsigned entry, dictionary_valid, type_allowed, role_allowed;
    struct ap_setup_number type, id, seed, format, data_port, control_port;
    struct ap_setup_number latency_ms, sample_rate, samples_per_frame, frames_per_packet;
    struct ap_setup_number format_index, apap, spf, is_media, compression;
    const unsigned char *buffered_key, *audio_mode;
    size_t buffered_key_size, audio_mode_size;
    unsigned buffered_key_present, audio_mode_present, audio_mode_valid;
    enum ap_setup_role role;
    const unsigned char *role_text, *uuid, *client_uuid;
    size_t role_size, uuid_size, client_uuid_size;
    unsigned uuid_present, uuid_valid, client_uuid_present, client_uuid_valid;
    /* Optional clientUUID is an instance hint, distinct from clientTypeUUID.
     * channelID is opaque peer metadata; its numeric view is diagnostic only. */
    const unsigned char *instance_uuid;
    size_t instance_uuid_size;
    unsigned instance_uuid_present, instance_uuid_valid;
    struct ap_setup_number session_type, control_type, channel_id;
    unsigned channel_id_kind;
    struct ap_setup_number wants_dedicated_socket, send_message_as_is;
};
/* Stream-130 subtype by clientTypeUUID (internal selectors). Type 130 alone
 * names neither the iAP2 tunnel nor a Playback V2 control session. */
enum ap_setup_data_kind {
    AP_SETUP_DATA_NONE,    /* not a valid type-130 entry */
    AP_SETUP_DATA_MISSING, /* type 130 without a string clientTypeUUID */
    AP_SETUP_DATA_IAP,
    AP_SETUP_DATA_SETTINGS,
    AP_SETUP_DATA_PLAYBACK,
    AP_SETUP_DATA_OVERLAY,
    AP_SETUP_DATA_UNKNOWN
};
enum ap_setup_data_kind ap_setup_data_kind(const struct ap_setup_descriptor *);
/* 1 for a canonical 8-4-4-4-12 hexadecimal UUID of either case. */
int ap_setup_uuid_valid(const unsigned char *, size_t);
/* Case-insensitive comparison of a peer UUID with a canonical constant. */
int ap_setup_uuid_equal(const unsigned char *, size_t, const char *);
/* Playback V2 SETUP contract: integer type 130, the playback clientTypeUUID,
 * a canonical clientUUID, integer sessionType/controlType/channelID when
 * present and Boolean or integer flags when present. Values of those fields
 * are not checked: their semantics are unconfirmed. */
int ap_setup_playback_valid(const struct ap_setup_descriptor *);
struct ap_setup_policy {
    const uint64_t *types;
    size_t type_count;
    const enum ap_setup_role *roles;
    size_t role_count;
};
void ap_setup_describe(const struct bp_view *, unsigned entry, const struct ap_setup_policy *,
                       struct ap_setup_descriptor *);
/* Invalid entries remain descriptors; the adapter owns all-or-nothing vs subset
 * acceptance. Only an invalid/empty/oversized array fails the whole parse. */
int ap_setup_parse_streams(const struct bp_view *, unsigned array, const struct ap_setup_policy *,
                           struct ap_setup_descriptor *, unsigned capacity, unsigned *count);
enum ap_setup_role ap_setup_classify_role(const unsigned char *, size_t);
/* NULL for absent/invalid/unknown; otherwise a static allowlisted wire name. */
const char *ap_setup_role_name(enum ap_setup_role);
/* Only explicit selectors with a known PCM meaning map here. Generic selectors
 * need transport/session context; the legacy 'speech' selector stays distinct. */
int ap_setup_pcm_role(enum ap_setup_role, unsigned *role);
#endif
