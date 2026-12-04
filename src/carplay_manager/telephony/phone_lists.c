#include "phone_lists.h"
#include "../../common/utf8.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

static unsigned be16(const unsigned char *p) {
    return (unsigned)p[0] << 8 | p[1];
}
static void put16(unsigned char *p, unsigned n) {
    p[0] = (unsigned char)(n >> 8);
    p[1] = (unsigned char)n;
}
static int next(const unsigned char **p, size_t *n, unsigned *tag, const unsigned char **v,
                size_t *len) {
    if (*n < IAP2_CONTROL_TLV_HEADER_BYTES) {
        return 0;
    }
    unsigned size = be16(*p);
    if (size < IAP2_CONTROL_TLV_HEADER_BYTES || size > *n) {
        return 0;
    }
    *tag = be16(*p + IAP2_CONTROL_TLV_TAG_OFFSET);
    *v = *p + IAP2_CONTROL_TLV_HEADER_BYTES;
    *len = size - IAP2_CONTROL_TLV_HEADER_BYTES;
    *p += size;
    *n -= size;
    return 1;
}
static int copy_text(char *out, const unsigned char *p, size_t n) {
    if (!n || n > CM_PHONE_TEXT_BYTES || p[n - 1] || memchr(p, 0, n - 1) ||
        !wcp_utf8_valid(p, n - 1)) {
        return 0;
    }
    memcpy(out, p, n);
    /* Bus text values occupy one line. */
    out[strcspn(out, "\r\n")] = 0;
    return 1;
}
static int entry(struct cm_phone_entry *out, const unsigned char *p, size_t n, int recent) {
    memset(out, 0, sizeof(*out));
    while (n) {
        unsigned tag;
        const unsigned char *v;
        size_t len;
        if (!next(&p, &n, &tag, &v, &len)) {
            return 0;
        }
        if (tag >= IAP2_LIST_RECENT_PROPERTY_COUNT) {
            continue;
        }
        if (out->present & (1u << tag)) {
            return 0;
        }
        out->present |= 1u << tag;
        switch (tag) {
        case IAP2_LIST_INDEX:
            if (len != sizeof(uint16_t) || be16(v) >= CM_PHONE_LIST_LIMIT) {
                return 0;
            }
            out->index = be16(v);
            break;
        case IAP2_LIST_REMOTE:
            if (!copy_text(out->remote, v, len)) {
                return 0;
            }
            break;
        case IAP2_LIST_NAME:
            if (!copy_text(out->name, v, len)) {
                return 0;
            }
            break;
        case IAP2_LIST_LABEL:
        case IAP2_LIST_ADDRESS_BOOK_ID: {
            char ignored[CM_PHONE_TEXT_BYTES];
            if (!copy_text(ignored, v, len)) {
                return 0;
            }
            break;
        }
        case IAP2_LIST_SERVICE:
            if (len != sizeof(uint8_t)) {
                return 0;
            }
            out->service = v[0];
            break;
        case IAP2_LIST_TYPE:
            if (len != sizeof(uint8_t)) {
                return 0;
            }
            out->type = v[0];
            break;
        case IAP2_LIST_OCCURRENCES:
            if (len != sizeof(uint8_t)) {
                return 0;
            }
            out->occurrences = v[0];
            break;
        case IAP2_LIST_TIMESTAMP:
            if (len != sizeof(uint64_t)) {
                return 0;
            }
            for (size_t i = 0; i < len; ++i) {
                out->timestamp = out->timestamp << 8 | v[i];
            }
            /* Java milliseconds and BAP calendar must not overflow. */
            if (out->timestamp > UINT64_C(253402300799)) {
                return 0;
            }
            break;
        case IAP2_LIST_DURATION:
            if (len != sizeof(uint32_t)) {
                return 0;
            }
            break;
        }
    }
    unsigned required =
        (1u << IAP2_LIST_INDEX) | (1u << IAP2_LIST_REMOTE) | (1u << IAP2_LIST_SERVICE);
    if (recent) {
        required |= 1u << IAP2_LIST_TYPE;
    }
    return (out->present & required) == required;
}
int cm_phone_lists_receive(struct cm_phone_lists *state, const unsigned char *p, size_t n) {
    struct cm_phone_lists update = {0}, candidate = *state;
    unsigned headers = 0, available_known[2] = {0}, count_known[2] = {0};
    while (n) {
        unsigned tag;
        const unsigned char *v;
        size_t len;
        if (!p || !next(&p, &n, &tag, &v, &len)) {
            return 0;
        }
        if (tag != IAP2_LIST_RECENTS_AVAILABLE && tag != IAP2_LIST_RECENT &&
            tag != IAP2_LIST_RECENTS_COUNT && tag != IAP2_LIST_FAVORITES_AVAILABLE &&
            tag != IAP2_LIST_FAVORITE && tag != IAP2_LIST_FAVORITES_COUNT) {
            continue;
        }
        int recent = tag <= IAP2_LIST_RECENTS_COUNT;
        unsigned which = recent ? 0u : 1u;
        struct cm_phone_list *list = recent ? &update.recents : &update.favorites;
        if (tag == IAP2_LIST_RECENT || tag == IAP2_LIST_FAVORITE) {
            struct cm_phone_entry e;
            if (!entry(&e, v, len, recent) || (list->seen & (1u << e.index))) {
                return 0;
            }
            list->entries[e.index] = e;
            list->seen |= 1u << e.index;
        } else {
            if (headers & (1u << tag)) {
                return 0;
            }
            headers |= 1u << tag;
            if (tag == IAP2_LIST_RECENTS_COUNT || tag == IAP2_LIST_FAVORITES_COUNT) {
                if (len != sizeof(uint16_t) || be16(v) > CM_PHONE_LIST_LIMIT) {
                    return 0;
                }
                list->count = be16(v);
                count_known[which] = 1;
            } else {
                if (len != sizeof(uint8_t) || v[0] > IAP2_CONTROL_TRUE) {
                    return 0;
                }
                list->available = v[0];
                available_known[which] = 1;
            }
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        struct cm_phone_list *dst = i ? &candidate.favorites : &candidate.recents;
        struct cm_phone_list *src = i ? &update.favorites : &update.recents;
        if (count_known[i]) {
            memset(dst, 0, sizeof(*dst));
            dst->count = src->count;
            dst->count_known = dst->available = 1;
        }
        if (available_known[i]) {
            dst->available = src->available;
        }
        if (src->seen && !dst->count_known) {
            return 0;
        }
        unsigned mask = (1u << dst->count) - 1u;
        if (src->seen & ~mask) {
            return 0;
        }
        for (unsigned j = 0; j < dst->count; ++j) {
            if (src->seen & (1u << j)) {
                dst->entries[j] = src->entries[j];
            }
        }
        dst->seen |= src->seen;
        if (!dst->available) {
            memset(dst, 0, sizeof(*dst));
        }
    }
    *state = candidate;
    return 1;
}
static int append(char *out, size_t cap, size_t *at, const char *format, ...) {
    va_list args;
    va_start(args, format);
    int n = vsnprintf(out + *at, cap - *at, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= cap - *at) {
        return 0;
    }
    *at += (size_t)n;
    return 1;
}
size_t cm_phone_lists_text(const struct cm_phone_lists *s, char *out, size_t cap) {
    size_t at = 0;
    for (unsigned i = 0; i < 2; ++i) {
        const struct cm_phone_list *l = i ? &s->favorites : &s->recents;
        const char *prefix = i ? "f" : "r";
        unsigned count =
            l->available && l->count_known && l->seen == ((1u << l->count) - 1u) ? l->count : 0;
        unsigned n = 0;
        for (unsigned j = 0; j < count; ++j) {
            if (l->entries[j].service == IAP2_LIST_SERVICE_CELLULAR) {
                ++n;
            }
        }
        if (!append(out, cap, &at, "%s.n:n:%u\n", prefix, n)) {
            return 0;
        }
        unsigned position = 0;
        for (unsigned at_entry = 0; at_entry < count; ++at_entry) {
            const struct cm_phone_entry *e = &l->entries[at_entry];
            if (e->service != IAP2_LIST_SERVICE_CELLULAR) {
                continue;
            }
            unsigned j = position++;
            /* FaceTime IDs must never become cellular tel: targets. */
            const char *remote = e->service == IAP2_LIST_SERVICE_CELLULAR ? e->remote : "";
            if (!append(out, cap, &at, "%s.%u.a:s:%s\n%s.%u.b:s:%s\n", prefix, j, remote, prefix, j,
                        e->name)) {
                return 0;
            }
            if (!i && !append(out, cap, &at, "r.%u.type:n:%u\nr.%u.ts:n:%llu\nr.%u.occ:n:%u\n", j,
                              e->type, j, (unsigned long long)e->timestamp, j, e->occurrences)) {
                return 0;
            }
        }
    }
    return at;
}
static void header(unsigned char *out, unsigned id, unsigned n) {
    memcpy(out, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES);
    put16(out + IAP2_CONTROL_CSM_LENGTH_OFFSET, n);
    put16(out + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET, id);
}
size_t cm_phone_lists_start(unsigned char *out, size_t cap) {
    size_t at = IAP2_CONTROL_CSM_HEADER_BYTES;
    /* Property request groups plus uint16 limits and combine=true. */
    size_t size = IAP2_CONTROL_CSM_HEADER_BYTES +
                  IAP2_CONTROL_TLV_HEADER_BYTES *
                      (2u + IAP2_LIST_RECENT_PROPERTY_COUNT + IAP2_LIST_FAVORITE_PROPERTY_COUNT) +
                  2u * (IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint16_t)) +
                  IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint8_t);
    if (cap < size) {
        return 0;
    }
    for (unsigned i = 0; i < 2; ++i) {
        unsigned count = i ? IAP2_LIST_FAVORITE_PROPERTY_COUNT : IAP2_LIST_RECENT_PROPERTY_COUNT;
        put16(out + at, IAP2_CONTROL_TLV_HEADER_BYTES * (count + 1));
        put16(out + at + IAP2_CONTROL_TLV_TAG_OFFSET,
              i ? IAP2_LIST_START_FAVORITES_PROPERTIES : IAP2_LIST_START_RECENTS_PROPERTIES);
        at += IAP2_CONTROL_TLV_HEADER_BYTES;
        for (unsigned tag = 0; tag < count; ++tag) {
            put16(out + at, IAP2_CONTROL_TLV_HEADER_BYTES);
            put16(out + at + IAP2_CONTROL_TLV_TAG_OFFSET, tag);
            at += IAP2_CONTROL_TLV_HEADER_BYTES;
        }
        put16(out + at, IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint16_t));
        put16(out + at + IAP2_CONTROL_TLV_TAG_OFFSET,
              i ? IAP2_LIST_START_FAVORITES_LIMIT : IAP2_LIST_START_RECENTS_LIMIT);
        put16(out + at + IAP2_CONTROL_TLV_HEADER_BYTES, CM_PHONE_LIST_LIMIT);
        at += IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint16_t);
        if (!i) {
            put16(out + at, IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint8_t));
            put16(out + at + IAP2_CONTROL_TLV_TAG_OFFSET, IAP2_LIST_START_COMBINE);
            out[at + IAP2_CONTROL_TLV_HEADER_BYTES] = IAP2_CONTROL_TRUE;
            at += IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint8_t);
        }
    }
    header(out, IAP2_MSG_START_LIST_UPDATES, (unsigned)at);
    return at;
}
size_t cm_phone_command(unsigned action, unsigned value, unsigned char *out, size_t cap) {
    unsigned id;
    if (value > IAP2_CONTROL_TRUE) {
        return 0;
    }
    switch (action) {
    case CARPLAY_PHONE_MUTE:
        id = IAP2_MSG_MUTE_STATUS_UPDATE;
        break;
    case CARPLAY_PHONE_HOLD:
        id = IAP2_MSG_HOLD_STATUS_UPDATE;
        break;
    case CARPLAY_PHONE_ACCEPT:
        id = IAP2_MSG_ACCEPT_CALL;
        break;
    case CARPLAY_PHONE_END:
        id = IAP2_MSG_END_CALL;
        break;
    case CARPLAY_PHONE_SWAP:
        id = IAP2_MSG_SWAP_CALLS;
        break;
    default:
        return 0;
    }
    size_t n = action == CARPLAY_PHONE_SWAP ? IAP2_CONTROL_CSM_HEADER_BYTES
                                            : CARPLAY_PHONE_COMMAND_CSM_BYTES;
    if (cap < n) {
        return 0;
    }
    header(out, id, (unsigned)n);
    if (n > IAP2_CONTROL_CSM_HEADER_BYTES) {
        put16(out + IAP2_CONTROL_CSM_HEADER_BYTES, IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint8_t));
        put16(out + IAP2_CONTROL_CSM_HEADER_BYTES + IAP2_CONTROL_TLV_TAG_OFFSET,
              action == CARPLAY_PHONE_MUTE || action == CARPLAY_PHONE_HOLD ? IAP2_TELEPHONY_STATUS
                                                                           : IAP2_TELEPHONY_ACTION);
        out[n - 1] = (unsigned char)value;
    }
    return n;
}
