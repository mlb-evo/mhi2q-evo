#include "playback_reply.h"
#include <string.h>

static int equal(const struct bp_view *v, unsigned obj, const char *name) {
    const unsigned char *p;
    size_t n;
    return bp_bytes(v, obj, BP_ASCII_STRING, &p, &n) && n == strlen(name) && !memcmp(p, name, n);
}
int ap_playback_scalar_capture(struct ap_playback_scalar *out, const struct bp_view *v,
                               unsigned obj) {
    struct bp_writer w;
    size_t n;
    bp_init(&w);
    int scalar = bp_copy_scalar(&w, v, obj);
    out->size = 0;
    if (scalar < 0 || !bp_finish(&w, (unsigned)scalar, &n) || n > sizeof(out->bytes)) {
        return 0;
    }
    memcpy(out->bytes, w.bytes, n);
    out->size = n;
    return 1;
}
int ap_playback_reply_capture(struct ap_playback_reply *out, const struct bp_view *v,
                              enum ap_playback_message message) {
    unsigned obj;
    memset(out, 0, sizeof(*out));
    out->message = message;
    out->requested =
        bp_dict(v, v->root, AP_PLAYBACK_KIND, &obj) && equal(v, obj, AP_PLAYBACK_REQUEST);
    if (!out->requested) {
        return 1;
    }
    if (bp_dict(v, v->root, AP_PLAYBACK_FIELD_MESSAGE_ID, &obj) &&
        !ap_playback_scalar_capture(&out->message_id, v, obj)) {
        return 0;
    }
    if (message == AP_PLAYBACK_MESSAGE_PROPERTY) {
        if (!bp_dict(v, v->root, AP_PLAYBACK_PROPERTY_FIELD, &obj) ||
            !ap_playback_scalar_capture(&out->property, v, obj)) {
            return 0;
        }
    }
    return 1;
}
static int scalar(struct bp_writer *w, const struct ap_playback_scalar *s) {
    struct bp_view v;
    return s->size && bp_open(&v, s->bytes, s->size) ? bp_copy_scalar(w, &v, v.root) : -1;
}
static int time_ms(struct bp_writer *w, unsigned ms) {
    unsigned keys[] = {bp_text(w, AP_PLAYBACK_TIME_VALUE), bp_text(w, AP_PLAYBACK_TIME_SCALE),
                       bp_text(w, AP_PLAYBACK_TIME_FLAGS), bp_text(w, AP_PLAYBACK_TIME_EPOCH)};
    unsigned values[] = {bp_int(w, ms), bp_int(w, AP_PLAYBACK_TIME_TIMESCALE),
                         bp_int(w, AP_PLAYBACK_TIME_VALID), bp_int(w, 0)};
    return bp_object(w, keys, values, sizeof(keys) / sizeof(keys[0]));
}
static int ranges(struct bp_writer *w, unsigned duration_ms) {
    unsigned keys[] = {bp_text(w, AP_PLAYBACK_RANGE_START), bp_text(w, AP_PLAYBACK_DURATION)};
    unsigned values[] = {time_ms(w, 0), time_ms(w, duration_ms)};
    unsigned range = bp_object(w, keys, values, sizeof(keys) / sizeof(keys[0]));
    return bp_array(w, &range, 1);
}
/* Bounds below are construction policy, independent of the wire format. */
enum { REPLY_FIELD_LIMIT = 12 };
static void field(struct bp_writer *w, unsigned *keys, unsigned *values, unsigned *n,
                  const char *name, int value) {
    keys[*n] = bp_text(w, name);
    values[(*n)++] = (unsigned)value;
}
static int envelope(struct bp_writer *writer, size_t inner_n, unsigned char *out, size_t cap,
                    size_t *size) {
    struct bp_writer *w = writer;
    if (inner_n > cap) {
        return 0;
    }
    memcpy(out, w->bytes, inner_n);
    bp_init(w);
    unsigned data_key = bp_text(w, AP_PLAYBACK_FIELD_DATA), data_value = bp_data(w, out, inner_n);
    unsigned params_key = bp_text(w, AP_PLAYBACK_FIELD_PARAMS);
    unsigned params_value = bp_object(w, &data_key, &data_value, 1);
    int root = bp_object(w, &params_key, &params_value, 1);
    if (root < 0 || !bp_finish(w, (unsigned)root, size) || *size > cap) {
        *size = 0;
        return 0;
    }
    memcpy(out, w->bytes, *size);
    return 1;
}
int ap_playback_reply_encode(const struct ap_playback_reply *r,
                             const struct ap_playback_scalar *uuid,
                             const struct ap_playback_state *s, unsigned char *out, size_t cap,
                             size_t *size) {
    struct bp_writer w;
    unsigned keys[REPLY_FIELD_LIMIT], values[REPLY_FIELD_LIMIT], n = 0;
    const char *type;
    size_t inner_n;
    *size = 0;
    if (!r->requested) {
        return 1;
    }
    switch (r->message) {
    case AP_PLAYBACK_MESSAGE_INFO:
        type = AP_PLAYBACK_INFO_REQUEST;
        break;
    case AP_PLAYBACK_MESSAGE_SEEK:
        type = AP_PLAYBACK_SEEK;
        break;
    case AP_PLAYBACK_MESSAGE_PROPERTY:
        type = AP_PLAYBACK_PROPERTY;
        break;
    default:
        return 1;
    }
    bp_init(&w);
    if (r->message == AP_PLAYBACK_MESSAGE_INFO) {
        unsigned ik[REPLY_FIELD_LIMIT], iv[REPLY_FIELD_LIMIT], count = 0;
        unsigned uk = bp_text(&w, AP_PLAYBACK_FIELD_ITEM_UUID), uv = scalar(&w, uuid);
        field(&w, ik, iv, &count, AP_PLAYBACK_FIELD_ITEM,
              bp_object(&w, &uk, &uv, uuid->size ? 1 : 0));
        field(&w, ik, iv, &count, AP_PLAYBACK_RATE,
              bp_real(&w, s->ready && s->playing ? 1.0 : 0.0));
        field(&w, ik, iv, &count, AP_PLAYBACK_READY, bp_bool(&w, s->ready));
        /* No decoder buffer/keep-up or frame counters are available on P5092. */
        if (s->ready && s->position_known) {
            field(&w, ik, iv, &count, AP_PLAYBACK_POSITION, time_ms(&w, s->position_ms));
        }
        if (s->ready && s->duration_known) {
            field(&w, ik, iv, &count, AP_PLAYBACK_DURATION, time_ms(&w, s->duration_ms));
            field(&w, ik, iv, &count, AP_PLAYBACK_SEEKABLE, ranges(&w, s->duration_ms));
        }
        field(&w, ik, iv, &count, AP_PLAYBACK_STATE,
              bp_text(&w, !s->ready    ? AP_PLAYBACK_LOADING
                          : s->playing ? AP_PLAYBACK_PLAYING
                                       : AP_PLAYBACK_PAUSED));
        field(&w, keys, values, &n, AP_PLAYBACK_INFO_FIELD, bp_object(&w, ik, iv, count));
    } else if (r->message == AP_PLAYBACK_MESSAGE_PROPERTY) {
        field(&w, keys, values, &n, AP_PLAYBACK_PROPERTY_KEY, scalar(&w, &r->property));
        struct bp_view property;
        if (s->ready && s->duration_known &&
            bp_open(&property, r->property.bytes, r->property.size) &&
            equal(&property, property.root, AP_PLAYBACK_SEEKABLE)) {
            field(&w, keys, values, &n, AP_PLAYBACK_PROPERTY_VALUE, ranges(&w, s->duration_ms));
        }
        /* Unknown properties have no value, matching DiPlay's null omission. */
    }
    field(&w, keys, values, &n, AP_PLAYBACK_FIELD_TYPE, bp_text(&w, type));
    field(&w, keys, values, &n, AP_PLAYBACK_KIND, bp_text(&w, AP_PLAYBACK_RESPONSE));
    if (r->message_id.size) {
        field(&w, keys, values, &n, AP_PLAYBACK_FIELD_MESSAGE_ID, scalar(&w, &r->message_id));
    }
    int inner = bp_object(&w, keys, values, n);
    if (inner < 0 || !bp_finish(&w, (unsigned)inner, &inner_n) || inner_n > cap) {
        return 0;
    }
    return envelope(&w, inner_n, out, cap, size);
}
int ap_playback_event_encode(unsigned event, const struct ap_playback_scalar *uuid,
                             unsigned char *out, size_t cap, size_t *size) {
    struct bp_writer w;
    unsigned keys[REPLY_FIELD_LIMIT], values[REPLY_FIELD_LIMIT], n = 0;
    size_t inner_n;
    bp_init(&w);
    field(&w, keys, values, &n, AP_PLAYBACK_FIELD_TYPE,
          bp_text(&w, event == AP_PLAYBACK_NOTIFY_ERROR ? AP_PLAYBACK_ERROR : AP_PLAYBACK_STATE));
    if (event == AP_PLAYBACK_NOTIFY_ERROR) {
        unsigned ek[] = {bp_text(&w, AP_PLAYBACK_ERROR_DOMAIN),
                         bp_text(&w, AP_PLAYBACK_ERROR_CODE)};
        unsigned ev[] = {bp_text(&w, ""), bp_signed_int(&w, AP_PLAYBACK_ERROR_INCOMPATIBLE_ASSET)};
        field(&w, keys, values, &n, AP_PLAYBACK_ERROR, bp_object(&w, ek, ev, 2));
        if (uuid->size) {
            field(&w, keys, values, &n, AP_PLAYBACK_FIELD_ITEM_UUID, scalar(&w, uuid));
        }
    } else {
        field(&w, keys, values, &n, AP_PLAYBACK_EVENT_NAME,
              bp_text(&w, event == AP_PLAYBACK_NOTIFY_PLAYING ? AP_PLAYBACK_PLAYING
                                                              : AP_PLAYBACK_PAUSED));
        if (event == AP_PLAYBACK_NOTIFY_PLAYING) {
            unsigned k = bp_text(&w, AP_PLAYBACK_FIELD_ITEM_UUID), v = scalar(&w, uuid);
            field(&w, keys, values, &n, AP_PLAYBACK_FIELD_ITEM,
                  bp_object(&w, &k, &v, uuid->size ? 1 : 0));
        }
    }
    int root = bp_object(&w, keys, values, n);
    *size = 0;
    return root >= 0 && bp_finish(&w, (unsigned)root, &inner_n) &&
           envelope(&w, inner_n, out, cap, size);
}

int ap_playback_load_encode(const struct ap_playback_scalar *uuid, uint64_t id, const char *url,
                            unsigned char *out, size_t cap, size_t *size) {
    struct bp_writer w;
    bp_init(&w);
    unsigned keys[] = {bp_text(&w, "FCUP_Response_URL"),
                       bp_text(&w, "FCUP_Response_IsContentKeyRequest"),
                       bp_text(&w, "FCUP_Response_RequestID")};
    unsigned vals[] = {bp_text(&w, url), bp_bool(&w, 0), bp_int(&w, id)};
    int request = bp_object(&w, keys, vals, 3);
    unsigned uk = bp_text(&w, AP_PLAYBACK_FIELD_ITEM_UUID);
    int value = scalar(&w, uuid);
    if (value < 0 || request < 0) {
        return 0;
    }
    unsigned uv = value;
    unsigned k[] = {bp_text(&w, AP_PLAYBACK_FIELD_TYPE), bp_text(&w, AP_PLAYBACK_KIND),
                    bp_text(&w, AP_PLAYBACK_REQUEST), bp_text(&w, AP_PLAYBACK_FIELD_ITEM)};
    unsigned v[] = {bp_text(&w, AP_PLAYBACK_UNHANDLED_URL), bp_text(&w, AP_PLAYBACK_REQUEST),
                    (unsigned)request, bp_object(&w, &uk, &uv, 1)};
    int root = bp_object(&w, k, v, 4);
    size_t n;
    return root >= 0 && bp_finish(&w, root, &n) && envelope(&w, n, out, cap, size);
}
