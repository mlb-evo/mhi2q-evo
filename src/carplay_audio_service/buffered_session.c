#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "buffered_session.h"
#include "../common/async_log.h"
#include "../../third_party/monocypher/monocypher.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
static int nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return fd < FD_SETSIZE && flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0 &&
           fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0;
}
void buffered_session_close(struct buffered_session *s) {
    if (s->listener >= 0) {
        close(s->listener);
    }
    if (s->fd >= 0) {
        close(s->fd);
    }
    pcm_output_close(&s->output);
    aac_decoder_close(&s->decoder);
    if (s->ring) {
        crypto_wipe(s->ring, BAP_BUFFER_BYTES);
        free(s->ring);
    }
    crypto_wipe(s, sizeof(*s));
    s->listener = s->fd = -1;
}
int buffered_session_open(struct buffered_session *s, const struct wai_buffered_configuration *c) {
    struct cp_ip_address local;
    struct sockaddr_storage address;
    socklen_t address_size;
    memset(s, 0, sizeof(*s));
    s->listener = s->fd = -1;
    if (c->packet_format > BAP_PACKET_RTP || c->format != WAC_FORMAT_REFERENCE_AAC_LC_48000 ||
        c->stream_type != RX_STREAM_MAIN_BUFFERED_AUDIO || c->reserved ||
        !cp_ip_decode(&local, c->bind) || !cp_ip_decode(&s->peer, c->peer) ||
        !cp_ip_valid(&s->peer, 0) || s->peer.version != local.version || !c->data_port ||
        !(address_size = cp_ip_sockaddr(&local, c->data_port, &address))) {
        errno = EINVAL;
        return 0;
    }
    s->packet_format = c->packet_format;
    s->cookie_ready = s->packet_format == BAP_PACKET_RTP;
    /* The SETUP key belongs to this type103 generation, never to HKDF/UDP. */
    s->ring = malloc(BAP_BUFFER_BYTES);
    if (!s->ring) {
        return 0;
    }
    memcpy(s->key, c->key, WAI_KEY_BYTES);
    s->listener = socket(address.ss_family, SOCK_STREAM, 0);
    if (s->listener < 0 || !nonblock(s->listener)) {
        return 0;
    }
    int reuse = 1;
    if (setsockopt(s->listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse))) {
        return 0;
    }
    if (bind(s->listener, (struct sockaddr *)&address, address_size) || listen(s->listener, 1) ||
        !aac_decoder_open(&s->decoder)) {
        return 0;
    }
    return 1;
}
int buffered_session_start(struct buffered_session *s) {
    const struct wac_format pcm = {WAC_MEDIA_RATE, WAC_MEDIA_CHANNELS, WAC_PCM_BITS};
    return pcm_output_open_pcm(&s->output, PCM_OUTPUT_MEDIA, &pcm, 0);
}
static int reset_output(struct buffered_session *s) {
    if (s->output.prepared && !pcm_output_reset(&s->output)) {
        return 0;
    }
    s->pending_bytes = s->output_started = s->expected_valid = 0;
    s->pending_record_bytes = s->segment_count = s->segment_index = 0;
    s->progress_ms = 0;
    aac_decoder_reset(&s->decoder);
    return 1;
}
static int save_cookie(struct buffered_session *s, uint64_t id, const unsigned char *p,
                       unsigned n) {
    if (!bap_aac_cookie(p, n)) {
        return 0;
    }
    for (unsigned i = 0; i < BAP_COOKIE_SLOTS; ++i) {
        if (s->cookies[i].used && s->cookies[i].id == id) {
            return 1;
        }
    }
    for (unsigned i = 0; i < BAP_COOKIE_SLOTS; ++i) {
        struct bap_cookie_slot *c = &s->cookies[i];
        if (!c->used) {
            c->used = 1;
            c->id = id;
            c->bytes = n;
            memcpy(c->data, p, n);
            return 1;
        }
    }
    return 0;
}
/* Extends a wrapping 32-bit RTP timestamp around the current timeline: the
 * next expected sample, else the anchor. Before any anchor the raw value
 * starts the timeline. */
static int rtp_extend(const struct buffered_session *s, int64_t value, int64_t *out) {
    if (!s->expected_valid && !s->anchored) {
        *out = (int64_t)(uint32_t)value;
        return 1;
    }
    int64_t reference = s->expected_valid ? s->expected_sample : s->anchor_sample;
    int64_t delta = wai_difference((uint32_t)value, (uint32_t)reference);
    if ((delta > 0 && reference > INT64_MAX - delta) ||
        (delta < 0 && reference < INT64_MIN - delta)) {
        return 0;
    }
    *out = reference + delta;
    return 1;
}
/* Extends a wrapping 24-bit RTP sequence number around the last record's. */
static int64_t sequence_extend(const struct buffered_session *s, int64_t value) {
    if (!s->sequence_valid) {
        return value & BAP_RTP_SEQUENCE_MASK;
    }
    int64_t delta = (int64_t)(((uint64_t)value - (uint64_t)s->sequence) & BAP_RTP_SEQUENCE_MASK);
    return s->sequence +
           (delta >= BAP_RTP_SEQUENCE_HALF ? delta - BAP_RTP_SEQUENCE_MODULUS : delta);
}
int buffered_session_command(struct buffered_session *s, const struct bap_command *command) {
    struct bap_command rtp;
    const struct bap_command *c = command;
    if (command->by_sequence > 1 || (command->by_sequence && (s->packet_format != BAP_PACKET_RTP ||
                                                              command->kind != BAP_FLUSH))) {
        return 0;
    }
    if (s->packet_format == BAP_PACKET_RTP && command->by_sequence) {
        rtp = *command;
        rtp.from_sample = rtp.has_from ? sequence_extend(s, rtp.from_sample) : 0;
        rtp.until_sample = rtp.has_until ? sequence_extend(s, rtp.until_sample) : 0;
        c = &rtp;
    } else if (s->packet_format == BAP_PACKET_RTP &&
               (command->kind == BAP_SET_RATE || command->kind == BAP_FLUSH)) {
        rtp = *command;
        if ((rtp.kind == BAP_SET_RATE && rtp.rate &&
             !rtp_extend(s, rtp.media_sample, &rtp.media_sample)) ||
            (rtp.kind == BAP_FLUSH && rtp.has_from &&
             !rtp_extend(s, rtp.from_sample, &rtp.from_sample)) ||
            (rtp.kind == BAP_FLUSH && rtp.has_until &&
             !rtp_extend(s, rtp.until_sample, &rtp.until_sample))) {
            return 0;
        }
        /* The captured pause flush is until-only ({flushUntilSeq, flushUntilTS}).
         * On the wrapping RTP circle an open lower bound would also discard the
         * next track, whose new rtpTime may lie "before" it (2026-12-02 car log:
         * resume at 3003471628 after flushUntilTS 4156773356 decoded but never
         * reached the driver). Bound it at the current timeline's anchor: it
         * still covers everything queued since that play started. */
        if (rtp.kind == BAP_FLUSH && rtp.has_until && !rtp.has_from && s->anchored) {
            rtp.has_from = 1;
            rtp.from_sample =
                s->anchor_sample < rtp.until_sample ? s->anchor_sample : rtp.until_sample;
        }
        c = &rtp;
    }
    if (c->kind == BAP_SET_COOKIE) {
        int ok = c->cookie_bytes <= BAP_COOKIE_BYTES &&
                 save_cookie(s, c->cookie_id, c->cookie, c->cookie_bytes);
        if (ok) {
            s->cookie_ready = 1;
        }
        return ok;
    }
    if (c->kind == BAP_SET_RATE) {
        if (c->rate > 1 || c->first_present > 1 || !reset_output(s)) {
            return 0;
        }
        s->running = c->rate;
        if (c->rate) {
            s->anchor_sample = c->media_sample;
            s->first_sample = c->first_present ? c->first_sample : c->media_sample;
            if (s->first_sample < s->anchor_sample) {
                s->first_sample = s->anchor_sample;
            }
            s->anchor_ms = c->due_ms;
            s->anchored = 1;
        }
        cp_log_printf("buffered_audio rate=%u anchor_ms=%llu\n", c->rate,
                      (unsigned long long)c->due_ms);
        return 1;
    }
    if (c->kind == BAP_FLUSH) {
        if (c->has_from > 1 || c->has_until > 1 ||
            (c->has_from && c->has_until && c->from_sample > c->until_sample)) {
            return 0;
        }
        if (!c->has_from && !c->has_until) {
            if (!reset_output(s)) {
                return 0;
            }
            s->discard_bytes = s->used;
            s->flush_count = 0;
            s->anchored = s->running = 0;
        } else {
            /* Union overlapping ranges; repeated pause flushes do not consume
             * one permanent slot each. Work stays bounded by BAP_FLUSH_SLOTS. */
            struct bap_command merged = *c;
            for (unsigned i = 0; i < s->flush_count;) {
                struct bap_command *old = &s->flush[i];
                if (old->by_sequence != merged.by_sequence) {
                    ++i;
                    continue;
                }
                int64_t a = merged.has_from ? merged.from_sample : INT64_MIN;
                int64_t b = merged.has_until ? merged.until_sample : INT64_MAX;
                int64_t x = old->has_from ? old->from_sample : INT64_MIN;
                int64_t y = old->has_until ? old->until_sample : INT64_MAX;
                if (a <= y && x <= b) {
                    merged.has_from = merged.has_from && old->has_from;
                    merged.has_until = merged.has_until && old->has_until;
                    if (x < a) {
                        merged.from_sample = x;
                    }
                    if (y > b) {
                        merged.until_sample = y;
                    }
                    s->flush[i] = s->flush[--s->flush_count];
                } else {
                    ++i;
                }
            }
            if (s->flush_count == BAP_FLUSH_SLOTS) {
                return 0;
            }
            if (!reset_output(s)) {
                return 0;
            }
            s->flush[s->flush_count++] = merged;
        }
        return 1;
    }
    return 0;
}
static void peek(const struct buffered_session *s, unsigned offset, unsigned char *p, unsigned n) {
    unsigned at = (s->head + offset) % BAP_BUFFER_BYTES;
    unsigned first = BAP_BUFFER_BYTES - at;
    if (first > n) {
        first = n;
    }
    memcpy(p, s->ring + at, first);
    memcpy(p + first, s->ring, n - first);
}
static void consume(struct buffered_session *s, unsigned n) {
    s->head = (s->head + n) % BAP_BUFFER_BYTES;
    s->used -= n;
}
/* The sender ending its TCP connection ends the data, not the lane: queued
 * records still play and the phone's TEARDOWN closes the lane. On pause the
 * phone closes the connection (2026-12-03 USB capture: ECONNRESET reported as
 * a lane failure right after SETRATEANCHORTIME rate 0). No second connection is
 * accepted, because a partial trailing record would misframe it. */
static int peer_closed(struct buffered_session *s, const char *reason) {
    close(s->fd);
    s->fd = -1;
    s->peer_closed = 1;
    cp_log_printf("buffered_audio peer_closed reason=%s received_bytes=%llu queued_bytes=%u\n",
                  reason, (unsigned long long)s->received_bytes, s->used);
    return 1;
}
static int receive_audio(struct buffered_session *s, uint64_t now) {
    if (s->peer_closed) {
        return 1;
    }
    if (s->fd < 0) {
        struct sockaddr_storage peer;
        socklen_t size = sizeof(peer);
        int fd = accept(s->listener, (struct sockaddr *)&peer, &size);
        if (fd < 0) {
            return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        }
        if (size > sizeof(peer) || !cp_ip_matches(&s->peer, &peer)) {
            close(fd);
            return 1;
        }
        if (!nonblock(fd)) {
            close(fd);
            return 0;
        }
        s->fd = fd;
    }
    for (unsigned budget = 0; budget < BAP_IO_BUDGET_BYTES && s->used < BAP_BUFFER_BYTES;) {
        unsigned at = (s->head + s->used) % BAP_BUFFER_BYTES;
        unsigned n = BAP_BUFFER_BYTES - s->used;
        if (n > BAP_BUFFER_BYTES - at) {
            n = BAP_BUFFER_BYTES - at;
        }
        if (n > BAP_IO_BUDGET_BYTES - budget) {
            n = BAP_IO_BUDGET_BYTES - budget;
        }
        ssize_t got = recv(s->fd, s->ring + at, n, 0);
        if (got < 0) {
            if (errno == ECONNRESET) {
                return peer_closed(s, "reset");
            }
            return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        }
        if (!got) {
            return peer_closed(s, "eof");
        }
        s->used += (unsigned)got;
        budget += (unsigned)got;
        s->received_bytes += (uint64_t)got;
        s->last_receive_ms = now;
    }
    return 1;
}
static int due(const struct buffered_session *s, int64_t sample, uint64_t *out) {
    int64_t delta;
    if ((s->anchor_sample > 0 && sample < INT64_MIN + s->anchor_sample) ||
        (s->anchor_sample < 0 && sample > INT64_MAX + s->anchor_sample)) {
        return 0;
    }
    delta = sample - s->anchor_sample;
    int64_t ms = delta / WAC_MEDIA_RATE * PCM_OUTPUT_MS_PER_SECOND +
                 delta % WAC_MEDIA_RATE * PCM_OUTPUT_MS_PER_SECOND / WAC_MEDIA_RATE;
    if (ms < 0 && (uint64_t)(-(ms + 1)) + 1 > s->anchor_ms) {
        return 0;
    }
    if (ms > 0 && s->anchor_ms > UINT64_MAX - (uint64_t)ms) {
        return 0;
    }
    *out = ms < 0 ? s->anchor_ms - (uint64_t)(-ms) : s->anchor_ms + (uint64_t)ms;
    return 1;
}
/* Applies a record's inline cookie or its cached cookie selection. */
static int take_cookie(struct buffered_session *s, const struct bap_packet *p) {
    if (p->cookie) {
        if (p->cookie_id_present &&
            !save_cookie(s, p->cookie_id, p->cookie, (unsigned)p->cookie_bytes)) {
            return 0;
        }
        s->cookie_ready = 1;
    } else if (p->cookie_id_present) {
        s->cookie_ready = 0;
        for (unsigned i = 0; i < BAP_COOKIE_SLOTS; ++i) {
            if (s->cookies[i].used && s->cookies[i].id == p->cookie_id) {
                s->cookie_ready = 1;
            }
        }
    }
    return 1;
}
static int flushed(const struct buffered_session *s, int64_t sample) {
    for (unsigned i = 0; i < s->flush_count; ++i) {
        const struct bap_command *f = &s->flush[i];
        if (!f->by_sequence && (!f->has_from || sample >= f->from_sample) &&
            (!f->has_until || sample < f->until_sample)) {
            return 1;
        }
    }
    return 0;
}
/* Sequence flushes cover whole records. Sequence numbers only grow along the
 * TCP stream, so a bound the stream has reached can match no later record
 * and its slot is released: repeated track changes never exhaust the slots. */
static int sequence_flushed(struct buffered_session *s, int64_t sequence) {
    int hit = 0;
    for (unsigned i = 0; i < s->flush_count;) {
        const struct bap_command *f = &s->flush[i];
        if (!f->by_sequence) {
            ++i;
            continue;
        }
        if (f->has_until && sequence >= f->until_sample) {
            s->flush[i] = s->flush[--s->flush_count];
            continue;
        }
        hit |= !f->has_from || sequence >= f->from_sample;
        ++i;
    }
    return hit;
}
/* Diagnostic policy: the first authentication failures of a lane are logged. */
#define BAP_FAILURE_LOGS 4u
int buffered_session_tick(struct buffered_session *s, uint64_t now) {
    if (!receive_audio(s, now)) {
        return 0;
    }
    /* Decoded records and records dropped without output have separate
     * budgets: after a track-change flush the ring can hold megabytes of the
     * old track, and draining it at the decode budget delayed the new track by
     * 2.8 s (2026-12-03 USB capture). */
    for (unsigned decoded = 0, dropped = 0;
         decoded < BAP_RECORDS_PER_TICK && dropped < BAP_DROPS_PER_TICK;) {
        if (s->pending_bytes) {
            uint64_t at;
            if (!due(s, s->pending_sample, &at)) {
                errno = EPROTO;
                return 0;
            }
            if (at > now + (s->output_started ? s->output.buffer_ms : 0)) {
                return 1;
            }
            struct wac_packet packet = {.timestamp = (uint32_t)s->pending_sample,
                                        .samples = s->pending_samples,
                                        .bytes = s->pending_bytes};
            if (!s->progress_ms) {
                s->progress_ms = now;
            }
            int rc = pcm_output_sink(&s->output,
                                     s->pcm + s->segment[s->segment_index].start *
                                                  WAC_MEDIA_CHANNELS * WAC_PCM_SAMPLE_BYTES,
                                     s->pending_bytes, &packet);
            if (s->output.driver_bytes != s->last_driver_bytes) {
                s->last_driver_bytes = s->output.driver_bytes;
                s->progress_ms = now;
            }
            if (rc < 0) {
                errno = s->output.error ? s->output.error : EIO;
                return 0;
            }
            if (!rc) {
                if (now - s->progress_ms >= WAI_DRIVER_STALL_MS) {
                    errno = ETIMEDOUT;
                    return 0;
                }
                return 1;
            }
            s->output_started = 1;
            if (++s->segment_index < s->segment_count) {
                unsigned next = s->segment[s->segment_index].start;
                s->pending_sample += (int64_t)next - s->segment[s->segment_index - 1u].start;
                s->pending_samples = s->segment[s->segment_index].count;
                s->pending_bytes = s->pending_samples * WAC_MEDIA_CHANNELS * WAC_PCM_SAMPLE_BYTES;
                continue;
            }
            s->pending_bytes = 0;
            consume(s, s->pending_record_bytes);
            s->pending_record_bytes = 0;
            ++s->delivered;
        }
        unsigned length_bytes =
            s->packet_format == BAP_PACKET_RTP ? BAP_RTP_LENGTH_BYTES : BAP_LENGTH_BYTES;
        unsigned overhead = s->packet_format == BAP_PACKET_RTP ? BAP_RTP_OVERHEAD : BAP_OVERHEAD;
        if (s->used < length_bytes) {
            return 1;
        }
        unsigned char length[BAP_LENGTH_BYTES];
        peek(s, 0, length, length_bytes);
        unsigned n = (unsigned)bap_be(length, length_bytes);
        if (n < length_bytes + overhead || n > length_bytes + BAP_RECORD_BYTES) {
            errno = EPROTO;
            return 0;
        }
        if (s->used < n) {
            return 1;
        }
        if (s->discard_bytes) {
            s->discard_bytes = s->discard_bytes > n ? s->discard_bytes - n : 0;
            consume(s, n);
            ++dropped;
            continue;
        }
        if (!s->running || !s->anchored) {
            return 1;
        }
        peek(s, length_bytes, s->record, n - length_bytes);
        struct bap_packet p;
        int opened = s->packet_format == BAP_PACKET_RTP
                         ? bap_rtp_open(s->key, s->record, n - length_bytes, s->plain, &p)
                         : bap_open(s->key, s->record, n - length_bytes, s->plain, &p);
        if (!opened) {
            ++s->auth_failures;
            if (s->failure_logs < BAP_FAILURE_LOGS) {
                ++s->failure_logs;
                /* The RTP/APAP header is not encrypted; never log key or payload. */
                cp_log_printf("buffered_audio auth_failure bytes=%u header=%02x%02x%02x%02x "
                              "%02x%02x%02x%02x\n",
                              n, s->record[0], s->record[1], s->record[2], s->record[3],
                              s->record[4], s->record[5], s->record[6], s->record[7]);
            }
            consume(s, n);
            ++dropped;
            continue;
        }
        if (s->packet_format == BAP_PACKET_RTP) {
            s->sequence = sequence_extend(s, p.sequence);
            s->sequence_valid = 1;
            if (sequence_flushed(s, s->sequence)) {
                /* A flushed record may still carry the stream's cookie. */
                if (!take_cookie(s, &p)) {
                    errno = EPROTO;
                    return 0;
                }
                consume(s, n);
                ++dropped;
                continue;
            }
            if (!p.unit_bytes) {
                /* Authenticated track-start marker: no audio, no timeline. */
                consume(s, n);
                ++dropped;
                continue;
            }
            if (!rtp_extend(s, p.sample, &p.sample)) {
                errno = EPROTO;
                return 0;
            }
        }
        s->last_sample = p.sample;
        s->last_sequence = p.sequence;
        if (p.sample > INT64_MAX - WAC_AAC_FRAME_SAMPLES) {
            errno = EPROTO;
            return 0;
        }
        int64_t end = p.sample + WAC_AAC_FRAME_SAMPLES;
        if (end <= s->first_sample || (s->expected_valid && end <= s->expected_sample)) {
            consume(s, n);
            ++dropped;
            continue;
        }
        unsigned keep_from = p.trim_start, keep_until = WAC_AAC_FRAME_SAMPLES - p.trim_end;
        if (p.sample < s->first_sample && s->first_sample - p.sample > keep_from) {
            keep_from = (unsigned)(s->first_sample - p.sample);
        }
        if (keep_from >= keep_until) {
            consume(s, n);
            ++dropped;
            continue;
        }
        /* Flushed edges are trimmed before the due check and a fully flushed
         * record is dropped undecoded. A pause flush leaves the already queued
         * old-timeline records in the ring; after a re-anchor whose rtpTime
         * lies "before" them on the RTP circle they map decades ahead and held
         * the head forever (2026-12-03 USB capture: head_due_in_ms=39396733 on
         * a record inside flushUntilSeq). Decoding them would also move
         * expected_sample past the new timeline and drop its records as
         * already played. The SETRATE/FLUSH reset already restarts the
         * decoder, so no continuity is lost. */
        while (keep_from < keep_until && flushed(s, p.sample + keep_from)) {
            ++keep_from;
        }
        while (keep_until > keep_from && flushed(s, p.sample + keep_until - 1)) {
            --keep_until;
        }
        if (keep_from >= keep_until) {
            /* A flushed record may still carry the stream's cookie. */
            if (!take_cookie(s, &p)) {
                errno = EPROTO;
                return 0;
            }
            consume(s, n);
            ++dropped;
            continue;
        }
        uint64_t at;
        if (!due(s, p.sample + keep_from, &at)) {
            errno = EPROTO;
            return 0;
        }
        if (at > now + s->output.buffer_ms) {
            s->head_waiting = 1;
            s->head_sample = p.sample;
            s->head_due_ms = at;
            return 1;
        }
        s->head_waiting = 0;
        if (!take_cookie(s, &p)) {
            errno = EPROTO;
            return 0;
        }
        if (!s->cookie_ready) {
            errno = EPROTO;
            return 0;
        }
        ++s->authenticated;
        if (!p.unit_bytes) {
            consume(s, n);
            ++dropped;
            continue;
        }
        if (!s->expected_valid || p.sample != s->expected_sample) {
            aac_decoder_reset(&s->decoder);
        }
        if (aac_decoder_decode(&s->decoder, p.unit, p.unit_bytes, s->pcm) !=
            WAC_AAC_FRAME_SAMPLES) {
            errno = EILSEQ;
            return 0;
        }
        s->decoded_samples += WAC_AAC_FRAME_SAMPLES;
        s->expected_sample = end;
        s->expected_valid = 1;
        s->segment_count = s->segment_index = 0;
        unsigned in_run = 0;
        for (unsigned frame = keep_from; frame < keep_until; ++frame) {
            if (!flushed(s, p.sample + frame)) {
                if (!in_run) {
                    if (s->segment_count == BAP_FLUSH_SLOTS + 1u) {
                        errno = EPROTO;
                        return 0;
                    }
                    s->segment[s->segment_count].start = frame;
                    s->segment[s->segment_count++].count = 0;
                    in_run = 1;
                }
                ++s->segment[s->segment_count - 1u].count;
            } else {
                in_run = 0;
            }
        }
        if (!s->segment_count) {
            consume(s, n);
            ++dropped;
            continue;
        }
        s->pending_sample = p.sample + s->segment[0].start;
        s->pending_samples = s->segment[0].count;
        s->pending_bytes = s->pending_samples * WAC_MEDIA_CHANNELS * WAC_PCM_SAMPLE_BYTES;
        s->pending_record_bytes = n;
        s->progress_ms = 0;
        ++decoded;
    }
    return 1;
}
