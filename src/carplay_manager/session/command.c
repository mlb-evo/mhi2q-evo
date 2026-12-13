#include "command.h"
#include "parameter.h"
#include "../airplay/http.h"
#include "../profile/commands.h"
#include "../profile/info.h"
#include "../../common/async_log.h"
#include <string.h>
static int equal(const unsigned char *text, size_t size, const char *name) {
    return size == strlen(name) && !memcmp(text, name, size);
}
static void resources_diagnostic(const struct bp_view *v, unsigned params, const char *channel) {
    unsigned resources, count;
    if (!bp_dict(v, params, WC_RESOURCES, &resources) || !bp_array_count(v, resources, &count)) {
        cp_log_printf("modes_changed channel=%s resources=missing_or_invalid\n", channel);
        return;
    }
    cp_log_printf("modes_changed channel=%s resources=%u truncated=%u\n", channel, count,
                  count > WC_RESOURCE_LOG_LIMIT);
    for (unsigned i = 0; i < count && i < WC_RESOURCE_LOG_LIMIT; ++i) {
        unsigned entry, obj;
        uint64_t id = 0, owner = 0, permanent = 0;
        if (!bp_array_at(v, resources, i, &entry)) {
            continue;
        }
        int id_valid = bp_dict(v, entry, WC_RESOURCE_ID, &obj) && bp_uint(v, obj, &id);
        int owner_valid = bp_dict(v, entry, WC_ENTITY, &obj) && bp_uint(v, obj, &owner);
        int permanent_valid =
            bp_dict(v, entry, WC_PERMANENT_ENTITY, &obj) && bp_uint(v, obj, &permanent);
        cp_log_printf("modes_resource channel=%s index=%u id_valid=%d id=%llu owner_valid=%d "
                      "owner=%llu permanent_valid=%d permanent=%llu\n",
                      channel, i, id_valid, (unsigned long long)id, owner_valid,
                      (unsigned long long)owner, permanent_valid, (unsigned long long)permanent);
    }
}
static void modes(const struct bp_view *v, const struct cp_hmi_platform *hmi, const char *channel) {
    unsigned params;
    struct dm_state state;
    if (bp_dict(v, v->root, WC_PARAMS, &params)) {
        resources_diagnostic(v, params, channel);
    }
    if (!bp_dict(v, v->root, WC_PARAMS, &params) || !dm_parse(v, params, &state)) {
        cp_log_puts("dsicarplay=modes_changed_invalid");
        return;
    }
    /* The native session keeps them until it is ready. */
    if (hmi && hmi->modes) {
        hmi->modes(hmi->context, &state);
    }
    cp_log_printf("dsicarplay=modes_changed screen=%d audio=%d phone=%d speech=%d speech_mode=%d "
                  "navigation=%d\n",
                  state.screen, state.audio, state.phone, state.speech, state.speech_mode,
                  state.navigation);
}
static void bluetooth(const struct bp_view *v, const struct cp_command_policy *policy,
                      void *context) {
    unsigned params, obj;
    const unsigned char *p;
    size_t n;
    char address[WC_BLUETOOTH_ADDRESS_BYTES + 1];
    if (!bp_dict(v, v->root, WC_PARAMS, &params) || !bp_dict_valid(v, params) ||
        !bp_dict(v, params, WC_DEVICE_ID, &obj) || !bp_bytes(v, obj, BP_ASCII_STRING, &p, &n) ||
        n != WC_BLUETOOTH_ADDRESS_BYTES) {
        cp_log_puts("bluetooth_handoff=requested action=not_performed "
                    "reason=device_id_missing_or_invalid");
        return;
    }
    memcpy(address, p, n);
    address[n] = 0;
    if (!carplay_info_mac_valid(address)) {
        cp_log_puts("bluetooth_handoff=requested action=not_performed reason=device_id_invalid");
        return;
    }
    policy->bluetooth(context, address);
}
unsigned cp_command_dispatch(const unsigned char *body, size_t size,
                             const struct cp_command_policy *policy,
                             const struct cp_hmi_platform *hmi, const char *channel,
                             void *context) {
    struct bp_view view;
    unsigned object;
    const unsigned char *type;
    size_t type_size;
    if (!bp_open(&view, body, size) || !bp_dict_valid(&view, view.root) ||
        !bp_dict(&view, view.root, WC_TYPE, &object) ||
        !bp_bytes(&view, object, BP_ASCII_STRING, &type, &type_size)) {
        cp_log_puts("command_invalid reason=plist_or_type_missing");
        return AP_HTTP_RESPONSE_OK;
    }
    if (policy->received) {
        policy->received(context, &view, type, type_size);
    }
    if (equal(type, type_size, WC_HID_SET_INPUT_MODE)) {
        int state;
        if (!dm_parse_text_input(&view, &state)) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
        int accepted = hmi && hmi->text_input && hmi->text_input(hmi->context, state);
        cp_log_printf("text_input channel=%s state=%d accepted=%d\n", channel, state, accepted);
        return accepted ? AP_HTTP_RESPONSE_OK : AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    if (equal(type, type_size, WC_MODES_CHANGED)) {
        modes(&view, hmi, channel);
    } else if (equal(type, type_size, WC_DISABLE_BLUETOOTH) ||
               equal(type, type_size, WC_DISABLE_BLUETOOTH_LEGACY)) {
        bluetooth(&view, policy, context);
    } else {
        char name[CP_PARAMETER_LOG_NAME_BYTES + 1];
        cp_parameter_log_name(name, type, type_size);
        cp_log_printf("command_not_found channel=%s type=%s type_bytes=%lu truncated=%u\n", channel,
                      name, (unsigned long)type_size, type_size > CP_PARAMETER_LOG_NAME_BYTES);
    }
    return AP_HTTP_RESPONSE_OK;
}

static const struct {
    const char *name;
    enum ap_playback_message message;
} playback_messages[] = {{AP_PLAYBACK_INSERT_ITEM, AP_PLAYBACK_MESSAGE_INSERT_ITEM},
                         {AP_PLAYBACK_REMOVE_ITEM, AP_PLAYBACK_MESSAGE_REMOVE_ITEM},
                         {AP_PLAYBACK_SET_RATE, AP_PLAYBACK_MESSAGE_SET_RATE},
                         {AP_PLAYBACK_SEEK, AP_PLAYBACK_MESSAGE_SEEK},
                         {AP_PLAYBACK_STOP, AP_PLAYBACK_MESSAGE_STOP},
                         {AP_PLAYBACK_INFO_REQUEST, AP_PLAYBACK_MESSAGE_INFO},
                         {AP_PLAYBACK_PROPERTY, AP_PLAYBACK_MESSAGE_PROPERTY},
                         {AP_PLAYBACK_SET_PROPERTY, AP_PLAYBACK_MESSAGE_SET_PROPERTY},
                         {AP_PLAYBACK_UNHANDLED_URL, AP_PLAYBACK_MESSAGE_UNHANDLED_URL},
                         {AP_PLAYBACK_STREAMING_KEY, AP_PLAYBACK_MESSAGE_STREAMING_KEY},
                         {AP_PLAYBACK_AUTHORIZE_ITEM, AP_PLAYBACK_MESSAGE_AUTHORIZE_ITEM},
                         {AP_PLAYBACK_REQUEST_UI, AP_PLAYBACK_MESSAGE_REQUEST_UI},
                         {AP_PLAYBACK_AUDIO_ONLY, AP_PLAYBACK_MESSAGE_AUDIO_ONLY}};
int cp_playback_control_parse(const unsigned char *body, size_t size,
                              struct cp_playback_command *c) {
    struct bp_view v;
    unsigned type, params, url;
    const unsigned char *text;
    size_t n;
    if (!body || !bp_open(&v, body, size) || !bp_dict_valid(&v, v.root) ||
        !bp_dict(&v, v.root, AP_PLAYBACK_FIELD_TYPE, &type) ||
        !bp_bytes(&v, type, BP_ASCII_STRING, &text, &n)) {
        return 0;
    }
    memset(c, 0, sizeof(*c));
    c->inner = v;
    if (equal(text, n, AP_PLAYBACK_AUDIO_ONLY)) {
        c->message = AP_PLAYBACK_MESSAGE_AUDIO_ONLY;
        return 1;
    }
    if (equal(text, n, AP_PLAYBACK_PARAMETERS)) {
        c->message = AP_PLAYBACK_MESSAGE_PARAMETERS;
        return 1;
    }
    if (!equal(text, n, AP_PLAYBACK_REQUEST_UI) ||
        !bp_dict(&v, v.root, AP_PLAYBACK_FIELD_PARAMS, &params) || !bp_dict_valid(&v, params) ||
        !bp_dict(&v, params, AP_PLAYBACK_UI_URL_KEY, &url) ||
        !bp_bytes(&v, url, BP_ASCII_STRING, &text, &n) || !equal(text, n, AP_PLAYBACK_UI_URL)) {
        return 0;
    }
    c->message = AP_PLAYBACK_MESSAGE_REQUEST_UI;
    return 1;
}
int cp_playback_command_parse(const unsigned char *body, size_t size,
                              struct cp_playback_command *c) {
    struct bp_view outer;
    unsigned params, data, object, kind;
    const unsigned char *inner;
    size_t inner_size, count;
    memset(c, 0, sizeof(*c));
    if (!body || !bp_open(&outer, body, size) || !bp_dict_valid(&outer, outer.root) ||
        !bp_dict(&outer, outer.root, AP_PLAYBACK_FIELD_PARAMS, &params) ||
        !bp_dict_valid(&outer, params) || !bp_dict(&outer, params, AP_PLAYBACK_FIELD_DATA, &data) ||
        !bp_bytes(&outer, data, BP_DATA, &inner, &inner_size) ||
        !bp_open(&c->inner, inner, inner_size) || !bp_dict_valid(&c->inner, c->inner.root) ||
        !bp_dict(&c->inner, c->inner.root, AP_PLAYBACK_FIELD_TYPE, &object) ||
        !bp_bytes(&c->inner, object, BP_ASCII_STRING, &c->type, &c->type_size)) {
        memset(c, 0, sizeof(*c));
        return 0;
    }
    /* Integer metadata is retained for existing diagnostics. Playback response
     * capture independently copies the original bounded scalar, including
     * string IDs, before this borrowed request view expires. */
    c->message_id_present =
        bp_dict(&c->inner, c->inner.root, AP_PLAYBACK_FIELD_MESSAGE_ID, &object) &&
        bp_object_info(&c->inner, object, &kind, &count) && kind == BP_INTEGER &&
        bp_uint(&c->inner, object, &c->message_id);
    c->message = AP_PLAYBACK_MESSAGE_UNKNOWN;
    for (unsigned i = 0; i < sizeof(playback_messages) / sizeof(playback_messages[0]); ++i) {
        if (equal(c->type, c->type_size, playback_messages[i].name)) {
            c->message = playback_messages[i].message;
        }
    }
    return 1;
}
unsigned cp_playback_command_dispatch(const unsigned char *body, size_t size, uint64_t stream_id,
                                      const struct cp_playback_player *player,
                                      const char *channel) {
    struct cp_playback_command c;
    char name[CP_PARAMETER_LOG_NAME_BYTES + 1];
    if (!cp_playback_command_parse(body, size, &c)) {
        cp_log_printf("playback_command channel=%s stream_id=%llu result=rejected "
                      "reason=invalid_envelope status=%u\n",
                      channel, (unsigned long long)stream_id, AP_HTTP_RESPONSE_BAD_REQUEST);
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    /* Only the message type and correlation are logged: items carry URLs. */
    cp_parameter_log_name(name, c.type, c.type_size);
    unsigned status = player && player->message ? player->message(player->context, stream_id, &c)
                                                : AP_HTTP_RESPONSE_UNAVAILABLE;
    cp_log_printf("playback_command channel=%s stream_id=%llu type=%s known=%u "
                  "message_id_present=%u player=%s status=%u\n",
                  channel, (unsigned long long)stream_id, name,
                  c.message != AP_PLAYBACK_MESSAGE_UNKNOWN, c.message_id_present,
                  player && player->message ? "present" : "absent", status);
    return status;
}
