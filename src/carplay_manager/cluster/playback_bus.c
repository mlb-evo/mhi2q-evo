#include "playback_bus.h"
#include "iphone_relay.h"
#include "../airplay/http.h"
#include "../../common/async_log.h"
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <string.h>

static const char url_http[] = "http://";
static const char url_https[] = "https://";

static pthread_mutex_t scope_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t next_scope;
static uint64_t get64(const unsigned char *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}
static void put64(unsigned char *p, uint64_t v) {
    for (unsigned i = 0; i < 8; i++) {
        p[7 - i] = (unsigned char)(v >> (i * 8));
    }
}
static unsigned get32(const unsigned char *p) {
    unsigned v = 0;
    for (unsigned i = 0; i < 4; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}
static void put32(unsigned char *p, unsigned v) {
    for (unsigned i = 0; i < 4; i++) {
        p[3 - i] = (unsigned char)(v >> (i * 8));
    }
}
static int send_frame(struct playback_bus *p, unsigned op, unsigned value,
                      const unsigned char *text, size_t n, uint64_t serial) {
    unsigned char frame[CPP_REQUEST_BYTES + CPP_URL_LIMIT] = {0};
    if (n > CPP_URL_LIMIT) {
        return 0;
    }
    put64(frame + CPP_SCOPE_OFFSET, p->scope);
    put64(frame + CPP_SERIAL_OFFSET, serial);
    put32(frame + CPP_OPCODE_OFFSET, op);
    put32(frame + CPP_VALUE_OFFSET, value);
    if (n) {
        memcpy(frame + CPP_TEXT_OFFSET, text, n);
    }
    return cluster_bus_signal(p->bus, CPHB_EVT_PLAYBACK, frame, CPP_REQUEST_BYTES + n);
}
static void end_relay(struct playback_bus *p) {
    iphone_close(&p->relay);
    p->relay_seek = 0;
    p->seek_size = p->info_size = 0;
}
static void ack(void *context, const unsigned char *frame) {
    struct playback_bus *p = context;
    unsigned status = get32(frame + CPP_STATUS_OFFSET);
    if (get64(frame) == p->scope && get64(frame + CPP_SERIAL_OFFSET) == 0 && status != CPP_OK) {
        p->failed = 1;
        return;
    }
    if (p->relay_seek && get64(frame) == p->scope &&
        get64(frame + CPP_SERIAL_OFFSET) == p->relay_seek) {
        p->relay_seek = 0;
        if (status == CPP_OK && playback_bus_allowed(p) && !p->terminal) {
            if (!ap_playback_reply_encode(&p->seek_response, &p->uuid, &p->state, p->seek_body,
                                          sizeof(p->seek_body), &p->seek_size)) {
                p->failed = 1;
            }
        } else if (!p->terminal) {
            cp_log_puts("iphone_relay seek_failed=1");
            p->failed = 1;
        }
        return;
    }
    if (!p->pending || get64(frame) != p->scope || get64(frame + CPP_SERIAL_OFFSET) != p->pending ||
        status > CPP_FORBIDDEN) {
        return;
    }
    if (p->done) {
        return;
    }
    if (p->operation == CPP_INFO && !p->opening && status == CPP_OK) {
        unsigned flags = get32(frame + CPP_STATE_OFFSET);
        unsigned position = get32(frame + CPP_POSITION_OFFSET);
        unsigned duration = get32(frame + CPP_DURATION_OFFSET);
        if ((flags & ~CPP_STATE_MASK) || position > INT_MAX || duration > INT_MAX ||
            (!(flags & CPP_STATE_READY) && flags) || ((flags & CPP_STATE_DURATION) && !duration)) {
            return;
        }
        p->state = (struct ap_playback_state){.ready = !!(flags & CPP_STATE_READY),
                                              .playing = !!(flags & CPP_STATE_PLAYING),
                                              .position_known = !!(flags & CPP_STATE_POSITION),
                                              .duration_known = !!(flags & CPP_STATE_DURATION),
                                              .position_ms = position,
                                              .duration_ms = duration};
    }
    p->status = status == CPP_OK          ? AP_HTTP_RESPONSE_OK
                : status == CPP_INVALID   ? AP_HTTP_RESPONSE_BAD_REQUEST
                : status == CPP_FORBIDDEN ? AP_HTTP_RESPONSE_FORBIDDEN
                                          : AP_HTTP_RESPONSE_UNAVAILABLE;
    if (status != CPP_OK && p->operation == CPP_PREPARE) {
        end_relay(p);
    }
    if (status == CPP_OK && p->operation == CPP_PREPARE && !p->opening) {
        p->stream = p->pending_stream;
        p->uuid = p->pending_uuid;
        p->item_serial = p->pending;
        p->terminal = 0;
    }
    if (status == CPP_OK && p->operation == CPP_STOP && !p->opening) {
        p->item_serial = 0;
        p->terminal = 0;
        p->event_count = 0;
        p->stream = 0;
        p->uuid.size = 0;
        p->reply_size = 0;
    }
    p->done = 1;
}
static void event(void *context, const unsigned char *frame) {
    struct playback_bus *p = context;
    unsigned kind = get32(frame + CPP_OPCODE_OFFSET);
    if (!p->ready || p->failed || p->terminal || p->connection != p->bus->connects ||
        !p->bus->connected || !p->item_serial || get64(frame + CPP_SCOPE_OFFSET) != p->scope ||
        get64(frame + CPP_SERIAL_OFFSET) != p->item_serial || get32(frame + CPP_VALUE_OFFSET) ||
        get32(frame + CPP_POSITION_OFFSET) || get32(frame + CPP_DURATION_OFFSET)) {
        return;
    }
    unsigned wire = kind == CPP_EVENT_PLAYING  ? AP_PLAYBACK_NOTIFY_PLAYING
                    : kind == CPP_EVENT_PAUSED ? AP_PLAYBACK_NOTIFY_PAUSED
                    : kind == CPP_EVENT_ERROR  ? AP_PLAYBACK_NOTIFY_ERROR
                                               : 0;
    if (!wire || (p->pending && !p->done && p->operation == CPP_PREPARE)) {
        return;
    }
    if (p->event_count == PLAYBACK_EVENT_QUEUE) {
        /* Bound memory and fail closed if the phone cannot drain transitions. */
        p->event_count = 0;
        wire = AP_PLAYBACK_NOTIFY_ERROR;
        p->failed = 1;
    }
    if (wire == AP_PLAYBACK_NOTIFY_ERROR) {
        end_relay(p);
        p->terminal = 1;
        p->event_count = 0; /* A terminal failure supersedes undelivered states. */
    }
    p->events[p->event_count++] = wire;
    cp_log_printf("playback_notification kind=%u stream=%llu item_serial=%llu queued=%u\n", wire,
                  (unsigned long long)p->stream, (unsigned long long)p->item_serial,
                  p->event_count);
}
size_t playback_bus_take_event(struct playback_bus *p, const unsigned char **body,
                               uint64_t *stream) {
    while (p->event_count) {
        unsigned kind = p->events[0];
        memmove(p->events, p->events + 1, --p->event_count * sizeof(p->events[0]));
        if (kind == AP_PLAYBACK_NOTIFY_PLAYING && !p->allowed) {
            continue;
        }
        size_t n = 0;
        if (!p->stream ||
            !ap_playback_event_encode(kind, &p->uuid, p->event_body, sizeof(p->event_body), &n)) {
            continue;
        }
        *body = p->event_body;
        *stream = p->stream;
        return n;
    }
    if (p->relay && playback_bus_allowed(p) && !p->terminal && p->item_serial &&
        !(p->pending && p->operation == CPP_PREPARE && !p->done)) {
        *stream = p->stream;
        if (p->seek_size) {
            size_t n = p->seek_size;
            p->seek_size = 0;
            *body = p->seek_body;
            return n;
        }
        if (p->info_size) {
            size_t n = p->info_size;
            p->info_size = 0;
            *body = p->info_body;
            return n;
        }
        *body = p->event_body;
        return iphone_request(p->relay, &p->uuid, p->event_body, sizeof(p->event_body));
    }
    return 0;
}
void playback_bus_init(struct playback_bus *p, struct cluster_bus *b) {
    memset(p, 0, sizeof(*p));
    p->bus = b;
    b->playback_context = p;
    b->playback_reply = ack;
    b->playback_event = event;
}
void playback_bus_reset(struct playback_bus *p) {
    end_relay(p);
    struct cluster_bus *b = p->bus;
    if (p->scope && b->connected) {
        (void)send_frame(p, CPP_END, 0, NULL, 0, 0);
    }
    playback_bus_init(p, b);
}
int playback_bus_allowed(const struct playback_bus *p) {
    return p && p->allowed && p->ready && !p->failed && p->bus->connected &&
           p->connection == p->bus->connects;
}
void playback_bus_park(struct playback_bus *p, int allowed) {
    if (p->allowed != !!allowed) {
        p->heartbeat = 0;
    }
    if (!allowed) {
        end_relay(p);
    }
    p->allowed = !!allowed;
}
static void bridge_failed(struct playback_bus *p) {
    if (p->stream && p->item_serial && !p->terminal && p->allowed) {
        p->terminal = 1;
        p->event_count = 1;
        p->events[0] = AP_PLAYBACK_NOTIFY_ERROR;
    }
}
void playback_bus_tick(struct playback_bus *p, uint64_t now) {
    if (p->relay_seek && now >= p->relay_deadline) {
        p->failed = 1;
    }
    if (!playback_bus_allowed(p)) {
        end_relay(p);
    }
    if (p->relay && p->item_serial && !p->terminal &&
        !(p->pending && p->operation == CPP_PREPARE && !p->done)) {
        iphone_tick(p->relay, now);
    }
    if (p->failed) {
        bridge_failed(p);
        p->failed = 0;
        p->ready = 0;
        p->status = AP_HTTP_RESPONSE_UNAVAILABLE;
        if (p->pending) {
            p->done = 1;
        }
        cluster_bus_session_reset(p->bus);
    }
    if (!p->bus->connected) {
        bridge_failed(p);
        p->ready = 0;
        return;
    }
    if (p->connection != p->bus->connects && p->pending && !p->opening) {
        p->status = AP_HTTP_RESPONSE_UNAVAILABLE;
        p->done = 1;
        p->ready = 0;
        return;
    }
    if (p->connection != p->bus->connects) {
        if (p->pending && !p->opening) {
            p->status = AP_HTTP_RESPONSE_UNAVAILABLE;
            p->done = 1;
        }
        pthread_mutex_lock(&scope_lock);
        p->scope = next_scope == UINT64_MAX ? 0 : ++next_scope;
        pthread_mutex_unlock(&scope_lock);
        if (!p->scope) {
            return;
        }
        p->connection = p->bus->connects;
        p->ready = 0;
        p->item_serial = 0;
        p->terminal = 0;
        p->event_count = 0;
        p->stream = 0;
        p->uuid.size = 0;
        p->reply_size = 0;
        p->opening = 1;
        p->pending = ++p->serial;
        p->done = 0;
        p->deadline = now + CPP_ACK_TIMEOUT_MS;
        (void)send_frame(p, CPP_OPEN, p->allowed, NULL, 0, p->pending);
    }
    if (p->opening && p->done) {
        p->ready = p->status == AP_HTTP_RESPONSE_OK;
        p->pending = p->opening = p->done = 0;
        if (!p->ready) {
            cluster_bus_session_reset(p->bus);
        }
    }
    if (p->pending && now >= p->deadline) {
        p->status = AP_HTTP_RESPONSE_UNAVAILABLE;
        p->done = 1;
        cluster_bus_session_reset(p->bus);
    }
    if ((p->ready || p->opening) && (!p->heartbeat || now >= p->heartbeat)) {
        (void)send_frame(p, CPP_PERMISSION, p->allowed, NULL, 0, 0);
        p->heartbeat = now + CPP_HEARTBEAT_MS;
    }
}
unsigned playback_bus_poll(struct playback_bus *p, uint64_t key, uint64_t now) {
    if (p->opening || !p->pending || p->key != key) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    if (!p->done &&
        (!p->bus->connected || p->connection != p->bus->connects || now >= p->deadline)) {
        p->done = 1;
        p->status = AP_HTTP_RESPONSE_UNAVAILABLE;
        cluster_bus_session_reset(p->bus);
    }
    if (!p->done) {
        return 0; /* internal pending, never an HTTP status */
    }
    unsigned status = p->status;
    p->reply_size = 0;
    if (status == AP_HTTP_RESPONSE_OK) {
        if (!p->allowed) {
            memset(&p->state, 0, sizeof(p->state));
        }
        if (!ap_playback_reply_encode(&p->response, &p->uuid, &p->state, p->reply, sizeof(p->reply),
                                      &p->reply_size)) {
            status = AP_HTTP_RESPONSE_UNAVAILABLE;
        }
        p->reply_stream = p->pending_stream;
    }
    p->pending = p->done = 0;
    return status;
}
size_t playback_bus_take_reply(struct playback_bus *p, uint64_t key, const unsigned char **body,
                               uint64_t *stream) {
    if (key != p->key || p->pending || !p->ready || !p->bus->connected ||
        p->connection != p->bus->connects) {
        return 0;
    }
    size_t n = p->reply_size;
    p->reply_size = 0;
    *body = p->reply;
    *stream = p->reply_stream;
    return n;
}
static int number(const struct bp_view *v, unsigned dict, const char *key, double *out) {
    unsigned object;
    return bp_dict(v, dict, key, &object) && bp_number(v, object, out) && isfinite(*out);
}
static int milliseconds(const struct bp_view *v, unsigned dict, unsigned *out) {
    double value, scale;
    if (!number(v, dict, AP_PLAYBACK_TIME_VALUE, &value) ||
        !number(v, dict, AP_PLAYBACK_TIME_SCALE, &scale) || value < 0 || scale <= 0) {
        return 0;
    }
    double ms = value / scale * CPP_MILLIS_PER_SECOND;
    if (!isfinite(ms) || ms < 0 || ms > INT_MAX) {
        return 0;
    }
    *out = (unsigned)ms;
    return 1;
}
unsigned playback_bus_command(struct playback_bus *p, uint64_t key, uint64_t stream,
                              const struct cp_playback_command *c, uint64_t now) {
    if (c->message == AP_PLAYBACK_MESSAGE_UNHANDLED_URL) {
        if (!playback_bus_allowed(p) || !p->relay || !p->item_serial || stream != p->stream ||
            p->terminal) {
            return AP_HTTP_RESPONSE_NOT_FOUND;
        }
        return iphone_response(p->relay, &c->inner);
    }
    if (p->pending && !p->opening) {
        return playback_bus_poll(p, key, now);
    }
    if (!p->ready || !p->bus->connected || !p->scope || p->serial == UINT64_MAX) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    if (c->message == AP_PLAYBACK_MESSAGE_AUDIO_ONLY) {
        /* No stream header on the session-wide command. Retire only our URL player. */
        if (!stream) {
            stream = p->stream;
        }
        if (!p->item_serial) {
            return AP_HTTP_RESPONSE_OK;
        }
    }
    if (p->stream && p->stream != stream && c->message != AP_PLAYBACK_MESSAGE_REQUEST_UI) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    /* DiPlay accepts these optional player hints without mutating native
     * playback. There is no setProperty response message or native job. */
    if (c->message == AP_PLAYBACK_MESSAGE_SET_PROPERTY) {
        cp_log_puts("playback_property result=accepted native_effect=none");
        return AP_HTTP_RESPONSE_OK;
    }
    const struct bp_view *v = &c->inner;
    unsigned op, value = 0, object;
    const unsigned char *url = NULL;
    size_t n = 0;
    switch (c->message) {
    case AP_PLAYBACK_MESSAGE_INSERT_ITEM:
        op = CPP_PREPARE;
        if (!bp_dict(v, v->root, AP_PLAYBACK_FIELD_ITEM, &object) || !bp_dict_valid(v, object)) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
        unsigned item = object;
        if (!bp_dict(v, item, AP_PLAYBACK_ITEM_URL, &object) ||
            !bp_bytes(v, object, BP_ASCII_STRING, &url, &n) || !n || n > CPP_URL_LIMIT ||
            !((n >= sizeof(url_http) && !memcmp(url, url_http, sizeof(url_http) - 1)) ||
              (n >= sizeof(url_https) && !memcmp(url, url_https, sizeof(url_https) - 1)))) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
        for (size_t i = 0; i < n; i++) {
            if (url[i] <= 0x20 || url[i] >= 0x7f) {
                return AP_HTTP_RESPONSE_BAD_REQUEST;
            }
        }
        if (bp_dict(v, item, AP_PLAYBACK_START_SECONDS, &object)) {
            double seconds;
            if (!bp_number(v, object, &seconds) || !isfinite(seconds) || seconds < 0 ||
                seconds * CPP_MILLIS_PER_SECOND > INT_MAX) {
                return AP_HTTP_RESPONSE_BAD_REQUEST;
            }
            value = (unsigned)(seconds * CPP_MILLIS_PER_SECOND);
        } else if (bp_dict(v, item, AP_PLAYBACK_START_TIME, &object) &&
                   !milliseconds(v, object, &value)) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
        break;
    case AP_PLAYBACK_MESSAGE_SET_RATE: {
        double rate;
        if (!number(v, v->root, AP_PLAYBACK_RATE, &rate) || (rate != 0 && rate != 1)) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
        op = rate == 1 ? CPP_PLAY : CPP_PAUSE;
        break;
    }
    case AP_PLAYBACK_MESSAGE_SEEK:
        op = CPP_SEEK;
        if (!bp_dict(v, v->root, AP_PLAYBACK_TIME, &object) || !milliseconds(v, object, &value)) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
        break;
    case AP_PLAYBACK_MESSAGE_INFO:
    case AP_PLAYBACK_MESSAGE_PROPERTY:
        op = CPP_INFO;
        break;
    case AP_PLAYBACK_MESSAGE_REQUEST_UI:
        op = CPP_REQUEST_UI;
        if (!p->stream || !p->item_serial) {
            return AP_HTTP_RESPONSE_UNAVAILABLE;
        }
        if (!stream) {
            stream = p->stream;
        }
        break;
    case AP_PLAYBACK_MESSAGE_AUDIO_ONLY:
    case AP_PLAYBACK_MESSAGE_STOP:
    case AP_PLAYBACK_MESSAGE_REMOVE_ITEM:
        op = CPP_STOP;
        break;
    default:
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    if (p->stream && p->stream != stream) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    if ((op == CPP_PLAY || op == CPP_SEEK || op == CPP_REQUEST_UI) && !p->allowed) {
        return AP_HTTP_RESPONSE_FORBIDDEN;
    }
    struct ap_playback_reply response = {0};
    struct ap_playback_scalar uuid = {0};
    if (op != CPP_REQUEST_UI && !ap_playback_reply_capture(&response, v, c->message)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    if (op == CPP_PREPARE) {
        unsigned item;
        if (bp_dict(v, v->root, AP_PLAYBACK_FIELD_ITEM, &item) &&
            bp_dict(v, item, AP_PLAYBACK_FIELD_ITEM_UUID, &object) &&
            !ap_playback_scalar_capture(&uuid, v, object)) {
            return AP_HTTP_RESPONSE_BAD_REQUEST;
        }
    }
    /* The phone returns FCUP data on this same control socket. A starting
     * seek cannot hold its transport reply until Cinemo has loaded the item.
     * Only the native ACK can produce the correlated player response. */
    if (p->relay_seek && op != CPP_STOP && op != CPP_PREPARE) {
        if (op != CPP_INFO || p->info_size) {
            return AP_HTTP_RESPONSE_UNAVAILABLE;
        }
        struct ap_playback_state loading = {0};
        return ap_playback_reply_encode(&response, &p->uuid, &loading, p->info_body,
                                        sizeof(p->info_body), &p->info_size)
                   ? AP_HTTP_RESPONSE_OK
                   : AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    char local[IPHONE_LOCAL_URL];
    if (op == CPP_PREPARE || op == CPP_STOP) {
        end_relay(p);
        if (op == CPP_PREPARE) {
            unsigned item;
            int hls = bp_dict(v, v->root, AP_PLAYBACK_FIELD_ITEM, &item) &&
                      iphone_streaming(v, item, url, n);
            cp_log_printf("playback_source streaming=%d item_uuid=%d\n", hls, uuid.size != 0);
            if (hls && uuid.size) {
                if (!playback_bus_allowed(p)) {
                    return AP_HTTP_RESPONSE_FORBIDDEN;
                }
                p->relay = iphone_open(url, n, local);
                if (!p->relay) {
                    cp_log_puts("iphone_relay open_failed=1");
                    return AP_HTTP_RESPONSE_UNAVAILABLE;
                }
                url = (const unsigned char *)local;
                n = strlen(local);
            }
        }
        p->event_count = 0;
    }
    if (op == CPP_SEEK && p->relay) {
        if (p->seek_size) {
            return AP_HTTP_RESPONSE_UNAVAILABLE;
        }
        uint64_t serial = ++p->serial;
        if (!send_frame(p, CPP_PERMISSION, p->allowed, NULL, 0, 0) ||
            !send_frame(p, op, value, NULL, 0, serial)) {
            return AP_HTTP_RESPONSE_UNAVAILABLE;
        }
        p->relay_seek = serial;
        p->relay_deadline = now + CPP_ACK_TIMEOUT_MS;
        p->seek_response = response;
        return AP_HTTP_RESPONSE_OK;
    }
    p->response = response;
    p->pending_uuid = uuid;
    p->reply_size = 0;
    memset(&p->state, 0, sizeof(p->state));
    p->pending_stream = stream;
    p->operation = op;
    p->key = key;
    p->pending = ++p->serial;
    p->deadline = now + CPP_ACK_TIMEOUT_MS;
    p->done = 0;
    /* Publish the latest Park decision before dispatch, including a command
     * admitted between the provider update and the periodic heartbeat tick. */
    if (!send_frame(p, CPP_PERMISSION, p->allowed, NULL, 0, 0) ||
        !send_frame(p, op, value, url, n, p->pending)) {
        p->pending = 0;
        if (op == CPP_PREPARE) {
            end_relay(p);
        }
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    return 0;
}
