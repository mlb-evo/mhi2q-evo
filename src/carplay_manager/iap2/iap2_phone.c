#include "iap2_phone.h"
#include "../../common/utf8.h"
#include <string.h>
struct field {
    const unsigned char *p;
    size_t n;
};
static unsigned read16(const unsigned char *p) {
    return ((unsigned)p[0] << 8) | p[1];
}
static int fields(const unsigned char *p, size_t n, struct field *f, unsigned mask) {
    memset(f, 0, sizeof(*f) * IAP2_PHONE_FIELD_LIMIT);
    while (n) {
        unsigned length, tag;
        if (n < IAP2_CONTROL_TLV_HEADER_BYTES)
            return 0;
        length = read16(p);
        tag = read16(p + sizeof(uint16_t));
        if (length < IAP2_CONTROL_TLV_HEADER_BYTES || length > n)
            return 0;
        if (tag < IAP2_PHONE_FIELD_LIMIT && (mask & IAP2_PHONE_PRESENT(tag))) {
            if (f[tag].p)
                return 0;
            f[tag].p = p + IAP2_CONTROL_TLV_HEADER_BYTES;
            f[tag].n = length - IAP2_CONTROL_TLV_HEADER_BYTES;
        }
        p += length;
        n -= length;
    }
    return 1;
}
static int text_field(struct field f, char *out) {
    if (!f.n || f.n > IAP2_PHONE_TEXT_BYTES || f.p[f.n - 1] || memchr(f.p, 0, f.n - 1) ||
        !wcp_utf8_valid(f.p, f.n - 1))
        return 0;
    memcpy(out, f.p, f.n);
    return 1;
}
static int scalar(struct field f, unsigned *out, unsigned max) {
    if (f.n != sizeof(unsigned char) || f.p[0] > max)
        return 0;
    *out = f.p[0];
    return 1;
}
int iap2_phone_decode(unsigned id, const unsigned char *p, size_t n,
                      struct iap2_phone_update *out) {
    struct field f[IAP2_PHONE_FIELD_LIMIT];
    struct iap2_phone_update u;
    unsigned mask, tag, present = 0;
    memset(out, 0, sizeof(*out));
    memset(&u, 0, sizeof(u));
    if (id == IAP2_MSG_COMMUNICATIONS_UPDATE) {
        u.family = IAP2_PHONE_COMMUNICATIONS;
        mask = IAP2_COM_REQUIRED | IAP2_PHONE_PRESENT(IAP2_COM_CELLULAR);
    } else if (id == IAP2_MSG_CALL_STATE_UPDATE) {
        u.family = IAP2_PHONE_CALLS;
        mask = IAP2_PHONE_PRESENT(IAP2_CALL_REMOTE) | IAP2_PHONE_PRESENT(IAP2_CALL_NAME) |
               IAP2_PHONE_PRESENT(IAP2_CALL_STATUS) | IAP2_PHONE_PRESENT(IAP2_CALL_DIRECTION) |
               IAP2_PHONE_PRESENT(IAP2_CALL_UUID) | IAP2_PHONE_PRESENT(IAP2_CALL_DISCONNECT_REASON);
    } else if (id == IAP2_MSG_POWER_UPDATE) {
        u.family = IAP2_PHONE_POWER;
        mask = IAP2_PHONE_PRESENT(IAP2_POWER_EXTERNAL) | IAP2_PHONE_PRESENT(IAP2_POWER_CHARGING) |
               IAP2_PHONE_PRESENT(IAP2_POWER_LEVEL);
    } else
        return 0;
    if ((!p && n) || !fields(p, n, f, mask))
        return 0;
    for (tag = 0; tag < IAP2_PHONE_FIELD_LIMIT; ++tag) {
        int ok = 1;
        if (!f[tag].p)
            continue;
        present |= IAP2_PHONE_PRESENT(tag);
        if (u.family == IAP2_PHONE_COMMUNICATIONS) {
            struct iap2_phone_communications *c = &u.value.communications;
            switch (tag) {
            case IAP2_COM_SIGNAL:
                ok = scalar(f[tag], &c->signal, IAP2_PHONE_SIGNAL_MAX);
                break;
            case IAP2_COM_REGISTRATION:
                ok = scalar(f[tag], &c->registration, IAP2_PHONE_REGISTRATION_MAX);
                break;
            case IAP2_COM_AIRPLANE:
                ok = scalar(f[tag], &c->airplane, IAP2_PHONE_TRUE);
                break;
            case IAP2_COM_CELLULAR:
                ok = scalar(f[tag], &c->cellular, IAP2_PHONE_TRUE);
                break;
            case IAP2_COM_CARRIER:
                ok = text_field(f[tag], c->carrier);
                break;
            }
        } else if (u.family == IAP2_PHONE_CALLS) {
            struct iap2_phone_call *c = &u.value.call;
            switch (tag) {
            case IAP2_CALL_REMOTE:
                ok = text_field(f[tag], c->remote);
                break;
            case IAP2_CALL_NAME:
                ok = text_field(f[tag], c->name);
                break;
            case IAP2_CALL_UUID:
                ok = text_field(f[tag], c->uuid);
                break;
            case IAP2_CALL_STATUS:
                ok = scalar(f[tag], &c->status, IAP2_CALL_DISCONNECTING);
                break;
            case IAP2_CALL_DIRECTION:
                ok = scalar(f[tag], &c->direction, IAP2_CALL_OUTGOING);
                break;
            case IAP2_CALL_DISCONNECT_REASON:
                ok = scalar(f[tag], &c->disconnect_reason, IAP2_CALL_DISCONNECT_REASON_MAX);
                break;
            }
        } else {
            struct iap2_phone_power *c = &u.value.power;
            switch (tag) {
            case IAP2_POWER_EXTERNAL:
                ok = scalar(f[tag], &c->external, IAP2_PHONE_TRUE);
                break;
            case IAP2_POWER_CHARGING:
                ok = scalar(f[tag], &c->charging, IAP2_CHARGING_COMPLETE);
                break;
            case IAP2_POWER_LEVEL:
                ok = f[tag].n == sizeof(uint16_t);
                if (ok) {
                    c->level = read16(f[tag].p);
                    ok = c->level <= IAP2_PHONE_BATTERY_MAX;
                }
                break;
            }
        }
        if (!ok)
            return 0;
    }
    if (u.family == IAP2_PHONE_CALLS) {
        struct iap2_phone_call *c = &u.value.call;
        if (!(present & IAP2_PHONE_PRESENT(IAP2_CALL_STATUS)))
            return 0;
        if (!c->uuid[0] && c->status != IAP2_CALL_DISCONNECTED)
            return 0;
        c->present = present;
    } else if (u.family == IAP2_PHONE_COMMUNICATIONS)
        u.value.communications.present = present;
    else
        u.value.power.present = present;
    *out = u;
    return 1;
}
int iap2_phone_communications_valid(const struct iap2_phone_communications *c) {
    /* Noncellular devices omit signal/registration/carrier. DSI has no per-field
     * validity; publish an invalid structure rather than invent missing values. */
    return (c->present & IAP2_COM_REQUIRED) == IAP2_COM_REQUIRED;
}
static int apply_update(struct iap2_phone_state *s, const struct iap2_phone_update *u) {
    if (u->family == IAP2_PHONE_COMMUNICATIONS) {
        const struct iap2_phone_communications *in = &u->value.communications;
        struct iap2_phone_communications *c = &s->communications;
#define MERGE(tag, field)                                                                          \
    if (in->present & IAP2_PHONE_PRESENT(tag))                                                     \
    c->field = in->field
        MERGE(IAP2_COM_SIGNAL, signal);
        MERGE(IAP2_COM_REGISTRATION, registration);
        MERGE(IAP2_COM_AIRPLANE, airplane);
        MERGE(IAP2_COM_CELLULAR, cellular);
        if (in->present & IAP2_PHONE_PRESENT(IAP2_COM_CARRIER))
            memcpy(c->carrier, in->carrier, sizeof(c->carrier));
        c->present |= in->present;
        if ((in->present & IAP2_PHONE_PRESENT(IAP2_COM_CELLULAR)) && !in->cellular) {
            c->present &=
                ~(IAP2_PHONE_PRESENT(IAP2_COM_SIGNAL) | IAP2_PHONE_PRESENT(IAP2_COM_REGISTRATION) |
                  IAP2_PHONE_PRESENT(IAP2_COM_CARRIER));
            c->signal = c->registration = 0;
            memset(c->carrier, 0, sizeof(c->carrier));
        }
#undef MERGE
    } else if (u->family == IAP2_PHONE_CALLS) {
        const struct iap2_phone_call *in = &u->value.call;
        struct iap2_phone_calls *c = &s->calls;
        unsigned i;
        if (!in->uuid[0]) {
            /* The no-active-calls bootstrap sentinel cannot erase identified
             * calls once updates have begun. */
            if (c->count)
                return 0;
            c->valid = 1;
        } else {
            for (i = 0; i < c->count && strcmp(c->items[i].uuid, in->uuid); ++i) {
            }
            if (in->status == IAP2_CALL_DISCONNECTED || in->status == IAP2_CALL_DISCONNECTING) {
                if (i < c->count) {
                    memmove(&c->items[i], &c->items[i + 1],
                            (c->count - i - 1) * sizeof(c->items[0]));
                    memset(&c->items[--c->count], 0, sizeof(c->items[0]));
                }
            } else {
                if (i == c->count) {
                    if (c->count == IAP2_PHONE_CALL_LIMIT)
                        return 0;
                    memset(&c->items[i], 0, sizeof(c->items[i]));
                    ++c->count;
                }
                struct iap2_phone_call *call = &c->items[i];
                call->status = in->status;
                if (in->present & IAP2_PHONE_PRESENT(IAP2_CALL_DIRECTION))
                    call->direction = in->direction;
                if (in->present & IAP2_PHONE_PRESENT(IAP2_CALL_REMOTE))
                    memcpy(call->remote, in->remote, sizeof(call->remote));
                if (in->present & IAP2_PHONE_PRESENT(IAP2_CALL_NAME))
                    memcpy(call->name, in->name, sizeof(call->name));
                memcpy(call->uuid, in->uuid, sizeof(call->uuid));
                call->present |= in->present;
            }
            c->valid = 1;
        }
    } else if (u->family == IAP2_PHONE_POWER) {
        const struct iap2_phone_power *in = &u->value.power;
        struct iap2_phone_power *c = &s->power;
        if (in->present & IAP2_PHONE_PRESENT(IAP2_POWER_EXTERNAL))
            c->external = in->external;
        if (in->present & IAP2_PHONE_PRESENT(IAP2_POWER_CHARGING))
            c->charging = in->charging;
        if (in->present & IAP2_PHONE_PRESENT(IAP2_POWER_LEVEL))
            c->level = in->level;
        c->present |= in->present;
    } else
        return 0;
    ++s->revisions[u->family];
    return 1;
}
int iap2_phone_apply_message(struct iap2_phone_state *s, unsigned id, const unsigned char *p,
                             size_t n, enum iap2_phone_family *family) {
    struct iap2_phone_update update;
    if (!iap2_phone_decode(id, p, n, &update) || !apply_update(s, &update)) {
        return 0;
    }
    *family = update.family;
    return 1;
}
