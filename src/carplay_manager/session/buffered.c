#include "buffered.h"
#include "../../common/async_log.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <limits.h>
#include <string.h>
/* Local scheduling policies, not protocol values. */
#define BAP_ANCHOR_LEAD_MS 150u
#define BAP_ANCHOR_LIMIT_MS 10000u
int cp_buffered_method(const struct ap_http_request *q) {
    return !strcmp(q->method, BAP_METHOD_COOKIE) || !strcmp(q->method, BAP_METHOD_ANCHOR) ||
           !strcmp(q->method, BAP_METHOD_RATE) || !strcmp(q->method, BAP_METHOD_RATE_ANCHOR) ||
           !strcmp(q->method, BAP_METHOD_FLUSH) ||
           (!strcmp(q->method, AP_HTTP_METHOD_POST) && ap_http_path_is(q->path, BAP_RATE_PATH));
}
static int uint_field(const struct bp_view *v, unsigned root, const char *name, uint64_t *out) {
    unsigned obj, kind;
    size_t n;
    return bp_dict(v, root, name, &obj) && bp_object_info(v, obj, &kind, &n) &&
           kind == BP_INTEGER && bp_uint(v, obj, out);
}
static int sample_field(const struct bp_view *v, const char *value, const char *scale,
                        int64_t *out) {
    unsigned obj;
    int64_t time;
    uint64_t timescale;
    return bp_dict(v, v->root, value, &obj) && bp_sint(v, obj, &time) &&
           uint_field(v, v->root, scale, &timescale) && timescale <= INT32_MAX &&
           bap_samples(time, (uint32_t)timescale, out);
}
/* A 32-bit RTP timestamp or 24-bit sequence field; the service extends it
 * around its timeline. */
static int rtp_field(const struct bp_view *v, const char *name, uint64_t limit, int64_t *out) {
    uint64_t value;
    if (!uint_field(v, v->root, name, &value) || value > limit) {
        return 0;
    }
    *out = (int64_t)value;
    return 1;
}
/* AirTunesTime, flattened in RTSP plists: networkTimeSecs counts seconds from
 * the 1970 epoch and networkTimeFrac is a 64-bit binary fraction. Evidence:
 * the diplay wired type-103 receiver (BufferedAudioStream.anchorPlist) and
 * xcertplay's shared NTP clock; the previous NTP-seconds/32-bit-fraction form
 * put the anchor decades away once the clock tracks the phone. */
static uint64_t network_ntp(int64_t seconds, uint64_t frac) {
    return ((uint64_t)(seconds + (int64_t)AP_TIME_NTP_EPOCH_SECONDS) << 32) |
           (frac >> BAP_NETWORK_FRACTION_SHIFT);
}
static int network_due(const struct airplay_clock *clock, const struct bp_view *v, uint64_t now,
                       uint64_t *out) {
    unsigned obj;
    int64_t seconds;
    uint64_t frac, timeline, flags;
    if (!bp_dict(v, v->root, BAP_NETWORK_SECONDS, &obj) || !bp_sint(v, obj, &seconds) ||
        seconds < -(int64_t)AP_TIME_NTP_EPOCH_SECONDS ||
        seconds > (int64_t)UINT32_MAX - (int64_t)AP_TIME_NTP_EPOCH_SECONDS ||
        !uint_field(v, v->root, BAP_NETWORK_FRACTION, &frac) ||
        !uint_field(v, v->root, BAP_NETWORK_TIMELINE, &timeline) || timeline != 0 ||
        !uint_field(v, v->root, BAP_NETWORK_FLAGS, &flags) || flags > UINT32_MAX) {
        return 0;
    }
    uint64_t ntp = network_ntp(seconds, frac);
    uint64_t local = airplay_clock_ntp(clock, airplay_clock_now_ns());
    double delta = airplay_clock_difference(ntp, local) * AP_TIME_MS_PER_SECOND;
    if (delta < -(double)BAP_ANCHOR_LIMIT_MS || delta > BAP_ANCHOR_LIMIT_MS ||
        (delta < 0 && -delta > now)) {
        return 0;
    }
    *out = delta < 0 ? now - (uint64_t)(-delta) : now + (uint64_t)delta;
    return 1;
}
static int anchor_reply(struct cp_buffered *b, const struct airplay_clock *clock,
                        struct bp_writer *w, int64_t sample, uint64_t due, uint32_t rate) {
    unsigned keys[12], values[12], count = 0;
    uint64_t now_ns = airplay_clock_now_ns(), now = now_ns / AP_TIME_NS_PER_MS;
    uint64_t target_ns = due >= now ? now_ns + (due - now) * AP_TIME_NS_PER_MS
                                    : now_ns - (now - due) * AP_TIME_NS_PER_MS;
    uint64_t ntp = airplay_clock_ntp(clock, target_ns);
    bp_init(w);
#define FIELD(name, val)                                                                           \
    do {                                                                                           \
        keys[count] = (unsigned)bp_text(w, name);                                                  \
        values[count++] = (unsigned)bp_signed_int(w, (int64_t)(val));                              \
    } while (0)
    FIELD(BAP_FIELD_RTP_TIME, (uint32_t)sample);
    FIELD(BAP_FIELD_MEDIA_VALUE, sample);
    FIELD(BAP_FIELD_MEDIA_SCALE, WAC_MEDIA_RATE);
    int64_t seconds = (int64_t)(ntp >> 32) - (int64_t)AP_TIME_NTP_EPOCH_SECONDS;
    FIELD(BAP_NETWORK_SECONDS, seconds);
    keys[count] = (unsigned)bp_text(w, BAP_NETWORK_FRACTION);
    values[count++] = (unsigned)bp_int(w, (uint64_t)(uint32_t)ntp << BAP_NETWORK_FRACTION_SHIFT);
    FIELD(BAP_NETWORK_TIMELINE, 0);
    FIELD(BAP_NETWORK_FLAGS, 0);
    FIELD(BAP_FIELD_RATE, rate);
    FIELD(BAP_FIELD_STATUS, 0);
#undef FIELD
    cp_log_printf("buffered_anchor_reply rtp_time=%u network_secs=%lld network_frac=%u rate=%u "
                  "due_in_ms=%lld\n",
                  (uint32_t)sample, (long long)seconds, (uint32_t)ntp, rate,
                  (long long)due - (long long)now);
    int root = bp_object(w, keys, values, count);
    size_t n;
    if (root < 0 || !bp_finish(w, (unsigned)root, &n) || n > sizeof(b->reply)) {
        return 0;
    }
    memcpy(b->reply, w->bytes, n);
    b->reply_bytes = n;
    return 1;
}
static enum cp_buffered_result answer(struct cp_buffered *b, unsigned status) {
    b->status = status;
    if (status != AP_HTTP_RESPONSE_OK) {
        b->reply_bytes = 0;
    }
    return CP_BUFFERED_REPLY;
}
enum cp_buffered_result cp_buffered_request(struct cp_buffered *b, const struct cp_audio_lane *lane,
                                            bool admitted, const struct airplay_clock *clock,
                                            struct bp_writer *w, const struct ap_http_request *q,
                                            const unsigned char *body, uint64_t now) {
    if (!cp_buffered_method(q)) {
        return CP_BUFFERED_NONE;
    }
    int cookie = !strcmp(q->method, BAP_METHOD_COOKIE);
    int get = !strcmp(q->method, BAP_METHOD_ANCHOR);
    int rate = !strcmp(q->method, BAP_METHOD_RATE);
    int anchor =
        !strcmp(q->method, BAP_METHOD_RATE_ANCHOR) ||
        (!strcmp(q->method, AP_HTTP_METHOD_POST) && ap_http_path_is(q->path, BAP_RATE_PATH));
    int flush = !strcmp(q->method, BAP_METHOD_FLUSH);
    int rtp = lane->buffered_packet_format == BAP_PACKET_RTP;
    b->reply_bytes = 0;
    if (!admitted || b->pending || lane->type != RX_STREAM_MAIN_BUFFERED_AUDIO ||
        !cp_audio_lane_ready(lane)) {
        return answer(b, AP_HTTP_RESPONSE_INVALID_STATE);
    }
    struct bp_view v;
    if (!bp_open(&v, body, q->body) || !bp_dict_valid(&v, v.root)) {
        return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
    }
    struct bap_command command = {0};
    unsigned obj;
    if (cookie) {
        const unsigned char *p;
        size_t n;
        command.kind = BAP_SET_COOKIE;
        if (!uint_field(&v, v.root, BAP_FIELD_COOKIE_ID, &command.cookie_id) ||
            !bp_dict(&v, v.root, BAP_FIELD_COOKIE, &obj) || !bp_bytes(&v, obj, BP_DATA, &p, &n) ||
            n > BAP_COOKIE_BYTES || !bap_aac_cookie(p, n)) {
            return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
        }
        command.cookie_bytes = (uint32_t)n;
        memcpy(command.cookie, p, n);
    } else if (flush && rtp) {
        /* Sequence numbers continue across tracks while every track starts a
         * new random RTP base (2026-12-03 USB capture: flushUntilSeq 8492123
         * named the packet at flushUntilTS and the next track continued at
         * 8492125). A sequence bound therefore never covers a later track and
         * expires once the stream passes it; flushUntilSeq selects that form.
         * Without it the bounds are RTP timestamps. The service unwraps both
         * and checks their order. */
        command.kind = BAP_FLUSH;
        command.by_sequence = bp_dict(&v, v.root, BAP_FIELD_FLUSH_UNTIL_SEQ, &obj);
        const char *from = command.by_sequence ? BAP_FIELD_FLUSH_FROM_SEQ : BAP_FIELD_FLUSH_FROM_TS;
        const char *until =
            command.by_sequence ? BAP_FIELD_FLUSH_UNTIL_SEQ : BAP_FIELD_FLUSH_UNTIL_TS;
        uint64_t limit = command.by_sequence ? BAP_RTP_SEQUENCE_MASK : UINT32_MAX;
        command.has_from = bp_dict(&v, v.root, from, &obj);
        command.has_until = bp_dict(&v, v.root, until, &obj);
        if ((command.has_from && !rtp_field(&v, from, limit, &command.from_sample)) ||
            (command.has_until && !rtp_field(&v, until, limit, &command.until_sample))) {
            return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
        }
        if (!command.by_sequence && !command.has_from &&
            bp_dict(&v, v.root, BAP_FIELD_FLUSH_FROM_SEQ, &obj)) {
            return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
        }
    } else if (flush) {
        command.kind = BAP_FLUSH;
        command.has_from = bp_dict(&v, v.root, BAP_FIELD_FLUSH_FROM_VALUE, &obj);
        command.has_until = bp_dict(&v, v.root, BAP_FIELD_FLUSH_UNTIL_VALUE, &obj);
        if ((command.has_from && !sample_field(&v, BAP_FIELD_FLUSH_FROM_VALUE,
                                               BAP_FIELD_FLUSH_FROM_SCALE, &command.from_sample)) ||
            (command.has_until &&
             !sample_field(&v, BAP_FIELD_FLUSH_UNTIL_VALUE, BAP_FIELD_FLUSH_UNTIL_SCALE,
                           &command.until_sample)) ||
            (command.has_from && command.has_until && command.from_sample > command.until_sample)) {
            return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
        }
        /* Seq-only flush cannot be interpreted as an unbounded timeline reset. */
        if ((!command.has_from && bp_dict(&v, v.root, BAP_FIELD_FLUSH_FROM_SEQ, &obj)) ||
            (!command.has_until && bp_dict(&v, v.root, BAP_FIELD_FLUSH_UNTIL_SEQ, &obj))) {
            return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
        }
    } else {
        double value;
        if (!bp_dict(&v, v.root, BAP_FIELD_RATE, &obj) || !bp_number(&v, obj, &value) ||
            (value != 0 && value != 1)) {
            return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
        }
        command.kind = BAP_SET_RATE;
        command.rate = (uint32_t)value;
        command.media_sample = b->anchor.media_sample;
        command.due_ms = now + (get || command.rate ? BAP_ANCHOR_LEAD_MS : 0);
        if (b->anchor.rate && command.due_ms >= b->anchor.due_ms) {
            uint64_t elapsed = command.due_ms - b->anchor.due_ms;
            if (elapsed > (uint64_t)INT64_MAX / WAC_MEDIA_RATE) {
                return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
            }
            int64_t advance = (int64_t)(elapsed * WAC_MEDIA_RATE / AP_TIME_MS_PER_SECOND);
            if (command.media_sample > INT64_MAX - advance) {
                return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
            }
            command.media_sample += advance;
        }
        if (!get && command.rate) {
            /* RTP lanes anchor on the packets' own timestamp domain. */
            if (rtp ? !rtp_field(&v, BAP_FIELD_RTP_TIME, UINT32_MAX, &command.media_sample)
                    : !sample_field(&v, BAP_FIELD_MEDIA_VALUE, BAP_FIELD_MEDIA_SCALE,
                                    &command.media_sample)) {
                return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
            }
            if (anchor && !network_due(clock, &v, now, &command.due_ms)) {
                return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
            }
            /* First-audible is media time, a different domain from RTP timestamps. */
            command.first_present =
                !rtp && bp_dict(&v, v.root, BAP_FIELD_FIRST_AUDIBLE_VALUE, &obj);
            if (command.first_present &&
                !sample_field(&v, BAP_FIELD_FIRST_AUDIBLE_VALUE, BAP_FIELD_FIRST_AUDIBLE_SCALE,
                              &command.first_sample)) {
                return answer(b, AP_HTTP_RESPONSE_BAD_REQUEST);
            }
        }
        if ((get || rate) &&
            !anchor_reply(b, clock, w, command.media_sample, command.due_ms, command.rate)) {
            return CP_BUFFERED_FAIL;
        }
        if (get) {
            return answer(b, AP_HTTP_RESPONSE_OK);
        }
    }
    if (++b->request_id == 0) {
        return CP_BUFFERED_FAIL;
    }
    command.request_id = b->request_id;
    b->command = command;
    crypto_wipe(&command, sizeof(command));
    b->generation = lane->state.generation;
    b->deadline = now + BAP_ASYNC_REPLY_MS;
    b->pending = 1;
    b->sent = b->done = 0;
    return CP_BUFFERED_PENDING;
}
int cp_buffered_ack(struct cp_buffered *b, const struct wai_message *m) {
    uint64_t id;
    if (m->lane != WAI_MEDIA || m->size != sizeof(id)) {
        return 0;
    }
    memcpy(&id, m->payload, sizeof(id));
    if (!b->pending || b->done || id != b->command.request_id ||
        m->stream_generation != b->generation) {
        return 1;
    }
    if (!m->stats.error && b->command.kind == BAP_SET_RATE) {
        b->anchor = b->command;
    }
    b->done = 1;
    b->status = m->stats.error ? AP_HTTP_RESPONSE_BAD_REQUEST : AP_HTTP_RESPONSE_OK;
    return 1;
}
static void finish(struct cp_buffered *b) {
    crypto_wipe(&b->command, sizeof(b->command));
    b->pending = b->sent = b->done = 0;
}
enum cp_buffered_result cp_buffered_poll(struct cp_buffered *b, const struct cp_audio_engine *e,
                                         unsigned i, uint64_t now) {
    if (!b->pending) {
        return CP_BUFFERED_NONE;
    }
    if (b->done) {
        finish(b);
        return answer(b, b->status);
    }
    struct cp_audio_lane *lane = &e->lane[i];
    if (!cp_audio_lane_ready(lane) || lane->state.generation != b->generation ||
        now >= b->deadline) {
        if (lane->state.generation == b->generation) {
            (void)cp_audio_close(e, i, CP_AUDIO_CLOSE_OTHER, "buffered_control_timeout");
            crypto_wipe(lane->buffered_key, sizeof(lane->buffered_key));
        }
        finish(b);
        return answer(b, AP_HTTP_RESPONSE_UNAVAILABLE);
    }
    if (!b->sent) {
        struct wai_message m;
        wai_init(&m, WAI_BUFFERED_COMMAND, e->helper->generation);
        m.lane = i;
        m.stream_generation = b->generation;
        m.size = sizeof(b->command);
        memcpy(m.payload, &b->command, m.size);
        int rc = wai_send(e->helper->fd, &m);
        crypto_wipe(&m, sizeof(m));
        if (rc < 0) {
            return CP_BUFFERED_FAIL;
        }
        b->sent = rc == 1;
    }
    return CP_BUFFERED_PENDING;
}
void cp_buffered_reset(struct cp_buffered *b) {
    uint64_t request_id = b->request_id;
    crypto_wipe(b, sizeof(*b));
    /* Request IDs never repeat within the service lifetime. */
    b->request_id = request_id;
}
unsigned cp_buffered_stream_id(struct cp_stream_ids *ids, const struct ap_setup_descriptor *d,
                               uint64_t seed, uint64_t *id) {
    if (d->id.present && !d->id.integer) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    *id = d->id.present ? d->id.value : seed;
    while (!d->id.present && cp_stream_ids_used(ids, *id)) {
        if (++*id == 0) {
            return AP_HTTP_RESPONSE_UNAVAILABLE;
        }
    }
    if (cp_stream_ids_used(ids, *id)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    return cp_stream_ids_reserve(ids, *id) ? AP_HTTP_RESPONSE_OK : AP_HTTP_RESPONSE_UNAVAILABLE;
}
void cp_buffered_lane(struct cp_audio_lane *lane, const struct ap_setup_descriptor *d, uint64_t id,
                      unsigned data_port) {
    memset(lane, 0, sizeof(*lane));
    lane->type = RX_STREAM_MAIN_BUFFERED_AUDIO;
    lane->audio_type = d->role;
    lane->id = id;
    lane->connection_id_present = d->id.present;
    lane->format = d->format.value;
    lane->role = WAI_PCM_MEDIA;
    lane->focus_required = 1;
    lane->data_port = data_port;
    lane->buffered_packet_format = d->apap.value ? BAP_PACKET_APAP : BAP_PACKET_RTP;
    memcpy(lane->buffered_key, d->buffered_key, sizeof(lane->buffered_key));
}
void cp_buffered_configure(const struct cp_audio_lane *lane, const struct cp_ip_address *bind,
                           const struct cp_ip_address *peer, struct cp_audio_packet *packet) {
    struct wai_buffered_configuration config;
    memset(&config, 0, sizeof(config));
    config.format = lane->format;
    cp_ip_encode(config.bind, bind);
    cp_ip_encode(config.peer, peer);
    config.data_port = lane->data_port;
    config.packet_format = lane->buffered_packet_format;
    config.stream_type = (uint32_t)lane->type;
    memcpy(config.key, lane->buffered_key, sizeof(config.key));
    packet->op = WAI_CONFIGURE_BUFFERED;
    packet->size = sizeof(config);
    memcpy(packet->payload, &config, sizeof(config));
    crypto_wipe(&config, sizeof(config));
}
