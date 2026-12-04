#include "../../common/utf8.h"
#include "modes.h"
#include "info.h"
#include "commands.h"
#include <string.h>
#include <limits.h>
#include "../input/knob_protocol.h"
#include "../input/playback_protocol.h"
#include <ctype.h>
static const int priorities[] = {AM_PRIORITY_HIGH, AM_PRIORITY_NORMAL};
static const int constraints[] = {AM_CONSTRAINT_LEVEL_1, AM_CONSTRAINT_LEVEL_2,
                                  AM_CONSTRAINT_LEVEL_3};
static const int speech[] = {AM_SPEECH_NONE, AM_SPEECH_OMITTED, AM_SPEECH_SPEAKING,
                             AM_SPEECH_RECOGNIZING};
static int field(struct bp_writer *w, unsigned *k, unsigned *v, unsigned *n, const char *name,
                 int value) {
    int a = bp_text(w, name), b = bp_signed_int(w, value);
    if (a < 0 || b < 0) {
        return 0;
    }
    k[*n] = (unsigned)a;
    v[(*n)++] = (unsigned)b;
    return 1;
}
int dm_media_button(const struct dm_request *q) {
    return q->kind == DM_COMMAND_BUTTON &&
           (q->argument == DM_BUTTON_SKIP_FORWARD || q->argument == DM_BUTTON_SKIP_BACKWARD);
}
int dm_media_report(const struct dm_request *q, unsigned current, unsigned *value) {
    if (!dm_media_button(q) ||
        (current != CPB_RELEASE && current != CPB_NEXT && current != CPB_PREVIOUS) ||
        (q->button_state != DM_BUTTON_PRESSED && q->button_state != DM_BUTTON_RELEASED)) {
        return 0;
    }
    unsigned usage = q->argument == DM_BUTTON_SKIP_FORWARD ? CPB_NEXT : CPB_PREVIOUS;
    *value = q->button_state == DM_BUTTON_PRESSED ? usage
             : current == usage                   ? CPB_RELEASE
                                                  : current;
    return 1;
}
int dm_validate(const struct dm_request *q) {
    unsigned i, mask = 0;
    if (q->kind == DM_COMMAND_UI_URL) {
        return q->url_present <= 1 &&
               (!q->url_present || (memchr(q->url, 0, sizeof(q->url)) &&
                                    wcp_utf8_valid((const unsigned char *)q->url, strlen(q->url))));
    }
    if (dm_media_button(q)) {
        return dm_media_report(q, CPB_RELEASE, &mask);
    }
    if (q->kind == DM_COMMAND_NIGHT) {
        return q->argument == 0 || q->argument == 1;
    }
    if (q->kind == DM_COMMAND_UI) {
        return q->argument >= DM_UI_UNKNOWN && q->argument <= DM_UI_NOW_PLAYING;
    }
    if (q->kind == DM_COMMAND_SIRI) {
        return q->argument >= DM_SIRI_PREWARM && q->argument <= DM_SIRI_STOP;
    }
    if (q->kind == DM_COMMAND_BUTTON || q->kind == DM_COMMAND_ROTARY) {
        unsigned char report[CK_REPORT_SIZE];
        return dm_input_report(q, 0, 0, 0, report);
    }
    if (q->kind != DM_COMMAND_MODES) {
        return 0;
    }
    if (q->resources > DM_RESOURCE_COUNT || q->apps > DM_APP_COUNT ||
        !memchr(q->reason, 0, sizeof(q->reason))) {
        return 0;
    }
    if (!wcp_utf8_valid((const unsigned char *)q->reason, strlen(q->reason))) {
        return 0;
    }
    for (i = 0; i < q->resources; i++) {
        const struct dm_resource_request *r = &q->resource[i];
        if ((r->id != DM_SCREEN && r->id != DM_AUDIO) || r->transfer < DM_TAKE ||
            r->transfer > DM_UNBORROW || r->priority < 0 || r->priority > DM_PRIORITY_LOW ||
            r->take < 0 || r->take > DM_CONSTRAINT_LEVEL_3 || r->borrow < 0 ||
            r->borrow > DM_CONSTRAINT_LEVEL_3 || r->unborrow < 0 ||
            r->unborrow > DM_CONSTRAINT_LEVEL_3 || (mask & (1u << r->id))) {
            return 0;
        }
        mask |= 1u << r->id;
    }
    mask = 0;
    for (i = 0; i < q->apps; i++) {
        const struct dm_app_request *a = &q->app[i];
        if (a->id < DM_PHONE || a->id > DM_SPEECH || a->speech < 0 ||
            a->speech > DM_SPEECH_RECOGNIZING || a->state > 1 || (mask & (1u << a->id))) {
            return 0;
        }
        mask |= 1u << a->id;
    }
    return q->resources || q->apps;
}
int dm_build_params(struct bp_writer *w, const struct dm_request *q) {
    unsigned pk[3], pv[3], pn = 0, items[DM_APP_COUNT], count = 0, i;
    unsigned k[6], v[6], n;
    int obj;
    if ((q->resources || q->apps) && !dm_validate(q)) {
        return -1;
    }
    for (i = 0; i < q->resources; i++) {
        const struct dm_resource_request *r = &q->resource[i];
        n = 0;
        if (!field(w, k, v, &n, WI_FIELD_RESOURCE_ID, r->id == DM_SCREEN ? AM_SCREEN : AM_AUDIO) ||
            !field(w, k, v, &n, WI_FIELD_TRANSFER_TYPE, r->transfer)) {
            return -1;
        }
        if (r->transfer == DM_TAKE || r->transfer == DM_BORROW) {
            if (!field(w, k, v, &n, WI_FIELD_TRANSFER_PRIORITY,
                       priorities[r->priority ? r->priority - 1 : 1])) {
                return -1;
            }
            if (r->transfer == DM_TAKE) {
                if (!field(w, k, v, &n, WI_FIELD_TAKE_CONSTRAINT,
                           constraints[r->take ? r->take - 1 : 0]) ||
                    !field(w, k, v, &n, WI_FIELD_BORROW_CONSTRAINT,
                           constraints[r->borrow ? r->borrow - 1 : 0])) {
                    return -1;
                }
            } else if (!field(w, k, v, &n, WI_FIELD_UNBORROW_CONSTRAINT,
                              constraints[r->unborrow ? r->unborrow - 1 : 0])) {
                return -1;
            }
        }
        obj = bp_object(w, k, v, n);
        if (obj < 0) {
            return -1;
        }
        items[count++] = (unsigned)obj;
    }
    if (count) {
        pk[pn] = (unsigned)bp_text(w, WC_RESOURCES);
        pv[pn++] = (unsigned)bp_array(w, items, count);
    }
    count = 0;
    for (i = 0; i < q->apps; i++) {
        const struct dm_app_request *a = &q->app[i];
        n = 0;
        if (!field(w, k, v, &n, DM_FIELD_APP_ID,
                   a->id == DM_PHONE        ? AM_PHONE
                   : a->id == DM_NAVIGATION ? AM_NAVIGATION
                                            : AM_SPEECH)) {
            return -1;
        }
        if (a->id == DM_SPEECH) {
            /* Speech zero means omitted in the native change structure. */
            if (!speech[a->speech]) {
                continue;
            }
            if (!field(w, k, v, &n, DM_FIELD_SPEECH_MODE, speech[a->speech])) {
                return -1;
            }
        } else {
            k[n] = (unsigned)bp_text(w, WI_FIELD_STATE);
            v[n++] = (unsigned)bp_bool(w, a->state);
        }
        obj = bp_object(w, k, v, n);
        if (obj < 0) {
            return -1;
        }
        items[count++] = (unsigned)obj;
    }
    if (count) {
        pk[pn] = (unsigned)bp_text(w, DM_FIELD_APP_STATES);
        pv[pn++] = (unsigned)bp_array(w, items, count);
    }
    if (q->reason[0]) {
        pk[pn] = (unsigned)bp_text(w, DM_FIELD_REASON);
        pv[pn++] = (unsigned)bp_text(w, q->reason);
    }
    obj = bp_object(w, pk, pv, pn);
    if (obj < 0) {
        return -1;
    }
    return obj;
}
int dm_encode(struct bp_writer *w, const struct dm_request *q, size_t *size) {
    unsigned rootk[2], rootv[2];
    int obj;
    if (!dm_validate(q)) {
        return 0;
    }
    bp_init(w);
    rootk[0] = (unsigned)bp_text(w, WC_TYPE);
    rootv[0] = (unsigned)bp_text(w, dm_command_name(q->kind));
    if (q->kind == DM_COMMAND_UI || q->kind == DM_COMMAND_UI_URL) {
        static const char *const urls[] = {
            NULL, NULL, "mobilephone:", "maps:", "music:", "nowplaying:"};
        const char *target =
            q->kind == DM_COMMAND_UI_URL ? (q->url_present ? q->url : NULL) : urls[q->argument];
        if (!target) {
            obj = bp_object(w, rootk, rootv, 1);
            return obj >= 0 && bp_finish(w, (unsigned)obj, size);
        }
        unsigned key = (unsigned)bp_text(w, DM_FIELD_URL);
        unsigned url = (unsigned)bp_text(w, target);
        obj = bp_object(w, &key, &url, 1);
    } else if (q->kind == DM_COMMAND_NIGHT) {
        unsigned key = (unsigned)bp_text(w, DM_FIELD_NIGHT);
        unsigned value = (unsigned)bp_bool(w, q->argument);
        obj = bp_object(w, &key, &value, 1);
    } else if (q->kind == DM_COMMAND_SIRI) {
        static const int actions[] = {AM_SIRI_PREWARM, AM_SIRI_START, AM_SIRI_STOP};
        unsigned key = (unsigned)bp_text(w, DM_FIELD_SIRI_ACTION);
        unsigned action = (unsigned)bp_signed_int(w, actions[q->argument]);
        obj = bp_object(w, &key, &action, 1);
    } else if (q->kind == DM_COMMAND_MODES) {
        obj = dm_build_params(w, q);
    } else {
        return 0;
    }
    if (obj < 0) {
        return 0;
    }
    rootk[1] = (unsigned)bp_text(w, WC_PARAMS);
    rootv[1] = (unsigned)obj;
    obj = bp_object(w, rootk, rootv, 2);
    return obj >= 0 && bp_finish(w, (unsigned)obj, size);
}
int dm_request_type(unsigned kind) {
    static const int types[] = {DM_REQUEST_MODE,   DM_REQUEST_UI,   DM_REQUEST_BUTTON,
                                DM_REQUEST_ROTARY, DM_REQUEST_SIRI, DM_REQUEST_NIGHT,
                                DM_REQUEST_UI_URL};
    return kind < DM_COMMAND_COUNT ? types[kind] : DM_REQUEST_START;
}
const char *dm_command_name(unsigned kind) {
    static const char *const names[] = {
        DM_COMMAND_CHANGE,       DM_COMMAND_REQUEST_UI, "postButtonEvent",    "postRotaryEvent",
        DM_COMMAND_REQUEST_SIRI, DM_COMMAND_SET_NIGHT,  DM_COMMAND_REQUEST_UI};
    return kind < DM_COMMAND_COUNT ? names[kind] : "startService";
}
int dm_input_report(const struct dm_request *q, unsigned buttons, int x, int y,
                    unsigned char *report) {
    unsigned bit = 0;
    report[CK_BUTTONS] = (unsigned char)buttons;
    report[CK_X] = (unsigned char)x;
    report[CK_Y] = (unsigned char)y;
    report[CK_WHEEL] = 0;
    if (q->kind == DM_COMMAND_ROTARY) {
        if (q->argument < CK_AXIS_MIN || q->argument > CK_AXIS_MAX) {
            return 0;
        }
        report[CK_WHEEL] = (unsigned char)q->argument;
        return 1;
    }
    if (q->kind != DM_COMMAND_BUTTON ||
        (q->button_state != DM_BUTTON_PRESSED && q->button_state != DM_BUTTON_RELEASED)) {
        return 0;
    }
    switch (q->argument) {
    case DM_BUTTON_SELECT:
        bit = CK_SELECT;
        break;
    case DM_BUTTON_HOME:
        bit = CK_HOME;
        break;
    case DM_BUTTON_BACK:
        bit = CK_BACK;
        break;
    case DM_BUTTON_LEFT:
        report[CK_X] = q->button_state == DM_BUTTON_PRESSED ? (unsigned char)CK_AXIS_MIN : 0;
        break;
    case DM_BUTTON_RIGHT:
        report[CK_X] = q->button_state == DM_BUTTON_PRESSED ? CK_AXIS_MAX : 0;
        break;
    case DM_BUTTON_UP:
        report[CK_Y] = q->button_state == DM_BUTTON_PRESSED ? (unsigned char)CK_AXIS_MIN : 0;
        break;
    case DM_BUTTON_DOWN:
        report[CK_Y] = q->button_state == DM_BUTTON_PRESSED ? CK_AXIS_MAX : 0;
        break;
    default:
        return 0;
    }
    if (bit) {
        report[CK_BUTTONS] =
            (unsigned char)(q->button_state == DM_BUTTON_PRESSED ? buttons | bit : buttons & ~bit);
    }
    return 1;
}
static int encode_hid(struct bp_writer *w, const char *uuid, const unsigned char *report,
                      unsigned bytes, size_t *size) {
    unsigned keys[3], values[3];
    bp_init(w);
    keys[0] = (unsigned)bp_text(w, CK_FIELD_TYPE);
    values[0] = (unsigned)bp_text(w, CK_COMMAND);
    keys[1] = (unsigned)bp_text(w, CK_FIELD_UUID);
    values[1] = (unsigned)bp_text(w, uuid);
    keys[2] = (unsigned)bp_text(w, CK_FIELD_REPORT);
    values[2] = (unsigned)bp_data(w, report, bytes);
    int root = bp_object(w, keys, values, 3);
    return root >= 0 && bp_finish(w, (unsigned)root, size);
}
int dm_encode_input(struct bp_writer *w, const unsigned char *report, size_t *size) {
    return encode_hid(w, CK_UUID, report, CK_REPORT_SIZE, size);
}
int dm_encode_playback(struct bp_writer *w, unsigned value, size_t *size) {
    if (value != CPB_RELEASE && value != CPB_NEXT && value != CPB_PREVIOUS) {
        return 0;
    }
    unsigned char report = (unsigned char)value;
    return encode_hid(w, CPB_UUID, &report, CPB_REPORT_SIZE, size);
}
int dm_config_validate(const struct dm_configuration *c) {
    unsigned i, j;
    if (!c || c->initial.kind != DM_COMMAND_MODES ||
        ((c->initial.resources || c->initial.apps) && !dm_validate(&c->initial)) ||
        c->resolution < DM_RESOLUTION_800 || c->resolution > DM_RESOLUTION_CUSTOM ||
        c->width <= 0 || c->height <= 0 || c->width > DM_CONFIG_DIMENSION_MAX ||
        c->height > DM_CONFIG_DIMENSION_MAX || c->x_offset < 0 || c->y_offset < 0 ||
        c->x_offset >= c->width || c->y_offset >= c->height || c->physical_width < 0 ||
        c->physical_height < 0 || c->physical_width > DM_CONFIG_DIMENSION_MAX ||
        c->physical_height > DM_CONFIG_DIMENSION_MAX || c->touch_width < 0 || c->touch_height < 0 ||
        c->touch_width > DM_CONFIG_DIMENSION_MAX || c->touch_height > DM_CONFIG_DIMENSION_MAX ||
        (c->right_hand_drive != 0 && c->right_hand_drive != 1) ||
        (c->night != 0 && c->night != 1) || (c->input_features & ~DM_INPUT_MASK) ||
        c->bluetooth_count > DM_CONFIG_BT_LIMIT || !memchr(c->name, 0, sizeof(c->name))) {
        return 0;
    }
    if (!wcp_utf8_valid((const unsigned char *)c->name, strlen(c->name))) {
        return 0;
    }
    for (i = 0; i < c->bluetooth_count; i++) {
        if (c->bluetooth[i][DM_CONFIG_BT_BYTES - 1] != 0) {
            return 0;
        }
        for (j = 0; j < DM_CONFIG_BT_BYTES - 1; j++) {
            if (j % DM_MAC_SEPARATOR_STRIDE == DM_MAC_SEPARATOR_STRIDE - 1
                    ? c->bluetooth[i][j] != ':'
                    : !isxdigit((unsigned char)c->bluetooth[i][j])) {
                return 0;
            }
        }
    }
    return 1;
}

static int value(const struct bp_view *v, unsigned item, const char *key, const char *const *names,
                 unsigned count, int *out) {
    unsigned obj, i;
    uint64_t raw;
    const unsigned char *text;
    size_t n;
    if (!bp_dict(v, item, key, &obj)) {
        *out = 0;
        return 1;
    }
    if (bp_uint(v, obj, &raw)) {
        /* The parser preserves signed -1 represented as a 64-bit plist integer. */
        if (raw == UINT64_MAX) {
            *out = -1;
            return 1;
        }
        if (raw > INT_MAX) {
            return 0;
        }
        *out = (int)raw;
        return 1;
    }
    if (!bp_bytes(v, obj, BP_ASCII_STRING, &text, &n)) {
        return 0;
    }
    for (i = 0; i < count; i++) {
        if (names[i] && strlen(names[i]) == n && !memcmp(names[i], text, n)) {
            *out = (int)i;
            return 1;
        }
    }
    return 0;
}
int dm_parse_text_input(const struct bp_view *v, int *state) {
    unsigned params, item, kind;
    size_t size;
    uint64_t mode;
    if (!bp_dict_valid(v, v->root) || !bp_dict(v, v->root, WC_PARAMS, &params) ||
        !bp_dict_valid(v, params) || !bp_dict(v, params, WC_HID_INPUT_MODE, &item) ||
        !bp_object_info(v, item, &kind, &size) || kind != BP_INTEGER || !bp_uint(v, item, &mode)) {
        return 0;
    }
    /* Stock CFDictionaryGetInt64 result is narrowed to its low 32 bits before
     * zero/nonzero normalization (dio 0x15ade8..0x15ae08). */
    *state = (uint32_t)mode ? DM_TEXT_INPUT_ACTIVE : DM_TEXT_INPUT_INACTIVE;
    return 1;
}
int dm_parse(const struct bp_view *v, unsigned params, struct dm_state *state) {
    static const char *const resources[] = {NULL, "mainScreen", "mainAudio"};
    static const char *const apps[] = {NULL, "speech", "phoneCall", "turnByTurn"};
    static const char *const entities[] = {NULL, "controller", "accessory"};
    static const char *const speeches[] = {"none", "speaking", "recognizing"};
    struct dm_state s = {0};
    unsigned array, count, i, item, group, mask;
    if (!bp_dict_valid(v, params)) {
        return 0;
    }
    for (group = 0; group < 2; group++) {
        mask = 0;
        if (!bp_dict(v, params, group ? DM_FIELD_APP_STATES : WC_RESOURCES, &array)) {
            continue;
        }
        if (!bp_array_count(v, array, &count) ||
            count > (group ? DM_APP_COUNT : DM_RESOURCE_COUNT)) {
            return 0;
        }
        for (i = 0; i < count; i++) {
            int id, owner, mode = 0;
            if (!bp_array_at(v, array, i, &item) || !bp_dict_valid(v, item) ||
                !value(v, item, group ? DM_FIELD_APP_ID : WC_RESOURCE_ID, group ? apps : resources,
                       group ? DM_APP_COUNT + 1u : DM_RESOURCE_COUNT + 1u, &id) ||
                id < 1 || id > (group ? (int)DM_APP_COUNT : (int)DM_RESOURCE_COUNT) ||
                (mask & (1u << id)) || !value(v, item, WC_ENTITY, entities, 3, &owner) ||
                owner < AM_NONE || owner > AM_ACCESSORY) {
                return 0;
            }
            mask |= 1u << id;
            if (!group) {
                if (id == AM_SCREEN) {
                    s.screen = owner;
                } else {
                    s.audio = owner;
                }
            } else if (id == AM_PHONE) {
                s.phone = owner;
            } else if (id == AM_NAVIGATION) {
                s.navigation = owner;
            } else {
                if (!value(v, item, DM_FIELD_SPEECH_MODE, speeches, 3, &mode) || mode < -1 ||
                    mode > 2) {
                    return 0;
                }
                /* String "none" is native -1; numeric zero is kept as zero. */
                unsigned obj;
                const unsigned char *p;
                size_t n;
                if (bp_dict(v, item, DM_FIELD_SPEECH_MODE, &obj) &&
                    bp_bytes(v, obj, BP_ASCII_STRING, &p, &n) && n == 4 && !memcmp(p, "none", 4)) {
                    mode = -1;
                }
                s.speech = owner;
                s.speech_mode = mode;
            }
        }
    }
    *state = s;
    return 1;
}
int dm_owner(int value) {
    return value == AM_CONTROLLER  ? DM_OWNER_PHONE
           : value == AM_ACCESSORY ? DM_OWNER_HU
                                   : DM_OWNER_UNKNOWN;
}
int dm_speech(int value) {
    return value == AM_SPEECH_SPEAKING      ? DM_SPEECH_SPEAKING
           : value == AM_SPEECH_RECOGNIZING ? DM_SPEECH_RECOGNIZING
                                            : DM_SPEECH_NONE;
}
