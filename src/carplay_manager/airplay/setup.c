#include "setup.h"
#include <string.h>
struct role_mapping {
    const char *name;
    enum ap_setup_role role;
    int pcm;
};
static const struct role_mapping roles[] = {
    {WAC_AUDIO_ROLE_COMPATIBILITY, AP_SETUP_ROLE_COMPATIBILITY, -1},
    {WAC_AUDIO_ROLE_DEFAULT, AP_SETUP_ROLE_DEFAULT, -1},
    {WAC_AUDIO_ROLE_ALERT, AP_SETUP_ROLE_ALERT, WAI_PCM_ANNOUNCEMENT},
    {WAC_AUDIO_ROLE_MEDIA, AP_SETUP_ROLE_MEDIA, WAI_PCM_MEDIA},
    {WAC_AUDIO_ROLE_TELEPHONY, AP_SETUP_ROLE_TELEPHONY, WAI_PCM_TELEPHONY},
    {WAC_AUDIO_ROLE_SPEECH_RECOGNITION, AP_SETUP_ROLE_SPEECH_RECOGNITION, WAI_PCM_SPEECH},
    {WAC_AUDIO_ROLE_SPEECH, AP_SETUP_ROLE_SPEECH, -1}};
enum ap_setup_role ap_setup_classify_role(const unsigned char *p, size_t n) {
    for (unsigned i = 0; i < sizeof(roles) / sizeof(roles[0]); ++i) {
        size_t j = 0;
        for (; j < n && j < strlen(roles[i].name); ++j) {
            unsigned char c = p[j], expected = (unsigned char)roles[i].name[j];
            if (c >= 'A' && c <= 'Z') {
                c += 'a' - 'A';
            }
            if (expected >= 'A' && expected <= 'Z') {
                expected += 'a' - 'A';
            }
            if (c != expected) {
                break;
            }
        }
        if (j == n && n == strlen(roles[i].name)) {
            return roles[i].role;
        }
    }
    return AP_SETUP_ROLE_UNKNOWN;
}
const char *ap_setup_role_name(enum ap_setup_role role) {
    for (unsigned i = 0; i < sizeof(roles) / sizeof(roles[0]); ++i) {
        if (roles[i].role == role) {
            return roles[i].name;
        }
    }
    return NULL;
}
int ap_setup_pcm_role(enum ap_setup_role role, unsigned *pcm) {
    for (unsigned i = 0; i < sizeof(roles) / sizeof(roles[0]); ++i) {
        if (roles[i].role == role && roles[i].pcm >= 0) {
            *pcm = (unsigned)roles[i].pcm;
            return 1;
        }
    }
    return 0;
}
static struct ap_setup_number number(const struct bp_view *v, unsigned entry, const char *key) {
    struct ap_setup_number n = {0};
    unsigned obj, kind;
    size_t size;
    n.present = bp_dict(v, entry, key, &obj);
    if (n.present) {
        n.valid = bp_uint(v, obj, &n.value);
        n.integer = n.valid && bp_object_info(v, obj, &kind, &size) && kind == BP_INTEGER;
    }
    return n;
}
void ap_setup_describe(const struct bp_view *v, unsigned entry, const struct ap_setup_policy *p,
                       struct ap_setup_descriptor *d) {
    unsigned obj;
    memset(d, 0, sizeof(*d));
    d->entry = entry;
    d->dictionary_valid = bp_dict_valid(v, entry);
    d->type = number(v, entry, AP_STREAM_FIELD_TYPE);
    d->id = number(v, entry, AP_STREAM_FIELD_ID);
    d->seed = number(v, entry, AP_STREAM_FIELD_SEED);
    d->format = number(v, entry, WAC_FIELD_AUDIO_FORMAT);
    d->data_port = number(v, entry, AP_STREAM_FIELD_DATA_PORT);
    d->control_port = number(v, entry, WAC_FIELD_CONTROL_PORT);
    d->latency_ms = number(v, entry, WAC_FIELD_AUDIO_LATENCY_MS);
    d->sample_rate = number(v, entry, AP_SETUP_SAMPLE_RATE);
    d->samples_per_frame = number(v, entry, AP_SETUP_SAMPLES_PER_FRAME);
    d->frames_per_packet = number(v, entry, AP_SETUP_FRAMES_PER_PACKET);
    d->format_index = number(v, entry, BAP_FIELD_INDEX);
    d->apap = number(v, entry, BAP_FIELD_PACKET_FORMAT);
    d->spf = number(v, entry, BAP_FIELD_SPF);
    d->is_media = number(v, entry, BAP_FIELD_IS_MEDIA);
    d->compression = number(v, entry, BAP_FIELD_COMPRESSION);
    d->buffered_key_present = bp_dict(v, entry, BAP_FIELD_KEY, &obj);
    if (d->buffered_key_present) {
        (void)bp_bytes(v, obj, BP_DATA, &d->buffered_key, &d->buffered_key_size);
    }
    d->audio_mode_present = bp_dict(v, entry, BAP_FIELD_MODE, &obj);
    d->audio_mode_valid = d->audio_mode_present &&
                          bp_bytes(v, obj, BP_ASCII_STRING, &d->audio_mode, &d->audio_mode_size);
    d->role = AP_SETUP_ROLE_ABSENT;
    if (bp_dict(v, entry, WAC_FIELD_AUDIO_TYPE, &obj)) {
        d->role = bp_bytes(v, obj, BP_ASCII_STRING, &d->role_text, &d->role_size)
                      ? ap_setup_classify_role(d->role_text, d->role_size)
                      : AP_SETUP_ROLE_INVALID;
    }
    d->uuid_present = bp_dict(v, entry, AP_STREAM_FIELD_UUID, &obj);
    d->uuid_valid = d->uuid_present && bp_bytes(v, obj, BP_ASCII_STRING, &d->uuid, &d->uuid_size);
    d->client_uuid_present = bp_dict(v, entry, AP_STREAM_FIELD_CLIENT_UUID, &obj);
    d->client_uuid_valid = d->client_uuid_present &&
                           bp_bytes(v, obj, BP_ASCII_STRING, &d->client_uuid, &d->client_uuid_size);
    d->instance_uuid_present = bp_dict(v, entry, AP_STREAM_FIELD_CLIENT_INSTANCE_UUID, &obj);
    d->instance_uuid_valid =
        d->instance_uuid_present &&
        bp_bytes(v, obj, BP_ASCII_STRING, &d->instance_uuid, &d->instance_uuid_size);
    d->session_type = number(v, entry, AP_STREAM_FIELD_SESSION_TYPE);
    d->control_type = number(v, entry, AP_STREAM_FIELD_CONTROL_TYPE);
    d->channel_id = number(v, entry, AP_STREAM_FIELD_CHANNEL_ID);
    if (bp_dict(v, entry, AP_STREAM_FIELD_CHANNEL_ID, &obj)) {
        size_t count;
        (void)bp_object_info(v, obj, &d->channel_id_kind, &count);
    }
    d->wants_dedicated_socket = number(v, entry, AP_STREAM_FIELD_WANTS_DEDICATED_SOCKET);
    d->send_message_as_is = number(v, entry, AP_STREAM_FIELD_SEND_MESSAGE_AS_IS);
    for (size_t i = 0; i < p->type_count; ++i) {
        if (d->type.valid && d->type.value == p->types[i]) {
            d->type_allowed = 1;
        }
    }
    for (size_t i = 0; i < p->role_count; ++i) {
        if (d->role == p->roles[i]) {
            d->role_allowed = 1;
        }
    }
}
int ap_setup_parse_streams(const struct bp_view *v, unsigned array, const struct ap_setup_policy *p,
                           struct ap_setup_descriptor *descriptors, unsigned capacity,
                           unsigned *count) {
    unsigned n;
    if (!bp_array_count(v, array, &n) || !n || n > capacity) {
        return 0;
    }
    for (unsigned i = 0; i < n; ++i) {
        unsigned entry;
        if (!bp_array_at(v, array, i, &entry)) {
            memset(&descriptors[i], 0, sizeof(descriptors[i]));
            continue;
        }
        ap_setup_describe(v, entry, p, &descriptors[i]);
    }
    *count = n;
    return 1;
}
static int hex_digit(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
/* Canonical UUID text layout: 8-4-4-4-12 digits; separator offsets. */
static const size_t uuid_separators[] = {8, 13, 18, 23};
int ap_setup_uuid_valid(const unsigned char *p, size_t n) {
    size_t next = 0;
    if (!p || n != RX_UUID_TEXT_BYTES) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        int dash = next < sizeof(uuid_separators) / sizeof(uuid_separators[0]) &&
                   i == uuid_separators[next];
        if (dash ? p[i] != '-' : !hex_digit(p[i])) {
            return 0;
        }
        next += (size_t)dash;
    }
    return 1;
}
int ap_setup_uuid_equal(const unsigned char *p, size_t n, const char *uuid) {
    if (!p || n != strlen(uuid)) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        unsigned char a = p[i], b = (unsigned char)uuid[i];
        if (a >= 'a' && a <= 'z') {
            a -= 'a' - 'A';
        }
        if (b >= 'a' && b <= 'z') {
            b -= 'a' - 'A';
        }
        if (a != b) {
            return 0;
        }
    }
    return 1;
}
enum ap_setup_data_kind ap_setup_data_kind(const struct ap_setup_descriptor *d) {
    if (!d->dictionary_valid || !d->type.integer || d->type.value != RX_STREAM_DATA) {
        return AP_SETUP_DATA_NONE;
    }
    if (!d->client_uuid_valid) {
        return AP_SETUP_DATA_MISSING;
    }
    if (ap_setup_uuid_equal(d->client_uuid, d->client_uuid_size, RX_DATA_CLIENT_TYPE_UUID)) {
        return AP_SETUP_DATA_IAP;
    }
    if (ap_setup_uuid_equal(d->client_uuid, d->client_uuid_size, RX_PLAYBACK_CLIENT_TYPE_UUID)) {
        return AP_SETUP_DATA_PLAYBACK;
    }
    if (ap_setup_uuid_equal(d->client_uuid, d->client_uuid_size, RX_OVERLAY_CLIENT_TYPE_UUID)) {
        return AP_SETUP_DATA_OVERLAY;
    }
    if (ap_setup_uuid_equal(d->client_uuid, d->client_uuid_size, RX_SETTINGS_CLIENT_TYPE_UUID)) {
        return AP_SETUP_DATA_SETTINGS;
    }
    return AP_SETUP_DATA_UNKNOWN;
}
static int optional_integer(const struct ap_setup_number *n) {
    return !n->present || n->integer;
}
static int optional_flag(const struct ap_setup_number *n) {
    return !n->present || n->valid;
}
int ap_setup_playback_valid(const struct ap_setup_descriptor *d) {
    /* P5092 proposes a noninteger channelID; DiPlay ignores it and does not
     * require clientUUID. Ownership is our issued StreamID in this session,
     * never channelID. Validate an explicit instance hint, but allow omission. */
    return ap_setup_data_kind(d) == AP_SETUP_DATA_PLAYBACK &&
           (!d->instance_uuid_present ||
            (d->instance_uuid_valid &&
             ap_setup_uuid_valid(d->instance_uuid, d->instance_uuid_size))) &&
           optional_integer(&d->session_type) && optional_integer(&d->control_type) &&
           optional_flag(&d->wants_dedicated_socket) && optional_flag(&d->send_message_as_is);
}
