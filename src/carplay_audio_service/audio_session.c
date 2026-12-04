#include "audio_session.h"
#include "../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static int64_t difference(uint32_t a, uint32_t b) {
    uint32_t n = a - b;
    return n >= WAC_TIMESTAMP_HALF ? (int64_t)n - WAC_TIMESTAMP_MODULUS : n;
}
static enum wac_result open_wireless(struct was_session *s, const unsigned char *wire, size_t n,
                                     unsigned char *out, size_t cap, struct wac_packet *packet) {
    return wac_open(&s->codec, wire, n, out, cap, packet);
}
static enum wac_result open_pcm(struct was_session *s, const unsigned char *wire, size_t n,
                                unsigned char *out, size_t cap, struct wac_packet *packet) {
    enum wac_result rc = wac_pcm_open(s->pcm_format, wire, n, out, cap, packet);
    if (rc != WAC_OK) {
        return rc;
    }
    if (!s->pcm_source_seen) {
        /* Leave space for an early reordered packet just before sequence zero. */
        packet->nonce = (uint64_t)packet->sequence + WAC_RTP_SEQUENCE_MODULUS;
        return WAC_OK;
    }
    if (packet->ssrc != s->pcm_ssrc) {
        return WAC_SOURCE;
    }
    unsigned forward = (packet->sequence - (unsigned)(s->pcm_highest & WAC_RTP_SEQUENCE_MASK)) &
                       WAC_RTP_SEQUENCE_MASK;
    if (forward < WAC_RTP_SEQUENCE_HALF) {
        if (UINT64_MAX - s->pcm_highest < forward) {
            return WAC_PACKET;
        }
        packet->nonce = s->pcm_highest + forward;
    } else {
        unsigned back = WAC_RTP_SEQUENCE_MODULUS - forward;
        if (back >= WAC_REPLAY_WINDOW_BITS || back > s->pcm_highest) {
            return WAC_REPLAY;
        }
        packet->nonce = s->pcm_highest - back;
    }
    if (packet->nonce <= s->pcm_highest &&
        (s->pcm_seen & (UINT64_C(1) << (s->pcm_highest - packet->nonce)))) {
        return WAC_REPLAY;
    }
    return WAC_OK;
}
/* Commit plaintext identity only after timeline/queue admission. A structurally
 * valid packet with an invalid timeline cannot move the replay window or pin a
 * new source. This is duplicate suppression, not cryptographic authenticity. */
static void pcm_admitted(struct was_session *s, const struct wac_packet *packet) {
    if (!s->pcm_source_seen) {
        s->pcm_source_seen = 1;
        s->pcm_ssrc = packet->ssrc;
        s->pcm_highest = packet->nonce;
        s->pcm_seen = 1;
    } else if (packet->nonce > s->pcm_highest) {
        uint64_t delta = packet->nonce - s->pcm_highest;
        s->pcm_seen =
            delta >= WAC_REPLAY_WINDOW_BITS ? UINT64_C(1) : (s->pcm_seen << delta) | UINT64_C(1);
        s->pcm_highest = packet->nonce;
    } else {
        s->pcm_seen |= UINT64_C(1) << (s->pcm_highest - packet->nonce);
    }
}
void was_close(struct was_session *s) {
    int saved = errno;
    if (!s) {
        return;
    }
    if (s->fd >= 0 && close(s->fd) < 0) {
        s->cleanup_errno = errno;
    }
    s->fd = -1;
    wac_clear(&s->codec);
    crypto_wipe(s->slots, sizeof(s->slots));
    s->queued = s->sink_slot = 0;
    s->port = s->pcm_source_seen = s->pcm_ssrc = 0;
    s->pcm_highest = s->pcm_seen = s->pcm_format = 0;
    s->open_packet = NULL;
    errno = saved;
}
const char *was_error_name(enum was_error error) {
    switch (error) {
    case WAS_OK:
        return "ok";
    case WAS_ARGUMENT:
        return "argument";
    case WAS_SOCKET:
        return "socket";
    case WAS_CLOCK:
        return "clock";
    case WAS_TIMELINE:
        return "timeline";
    case WAS_SINK:
        return "sink";
    case WAS_STALE:
        return "stale";
    }
    return "unknown";
}
static int fail(struct was_session *s, enum was_error error) {
    int saved = errno;
    struct was_failure *f = &s->failure;
    const struct was_slot *head = NULL;
    s->error = error;
    f->socket_errno = error == WAS_SOCKET ? saved : 0;
    f->queued = s->queued;
    f->capacity = s->capacity;
    f->sink_slot = s->sink_slot;
    f->rate = s->codec.format.rate;
    f->anchored = s->anchored;
    f->playing = s->playing;
    f->origin = s->origin;
    f->expected = s->expected;
    if (s->sink_slot && s->sink_slot <= WAS_SLOTS && s->slots[s->sink_slot - 1u].occupied) {
        head = &s->slots[s->sink_slot - 1u];
    } else {
        for (unsigned i = 0; i < WAS_SLOTS; ++i) {
            if (s->slots[i].occupied &&
                (!head || difference(s->slots[i].packet.timestamp, head->packet.timestamp) < 0)) {
                head = &s->slots[i];
            }
        }
    }
    if (head) {
        int64_t delta = difference(head->packet.timestamp, s->origin);
        f->head_present = 1;
        f->head_sequence = head->packet.sequence;
        f->head_timestamp = head->packet.timestamp;
        f->head_bytes = head->packet.bytes;
        if (s->anchored && f->rate && delta >= 0) {
            uint64_t offset = (uint64_t)delta * WAS_MS_PER_SECOND / f->rate;
            if (offset <= UINT64_MAX - s->play_at) {
                f->due_valid = 1;
                f->due_ms = s->play_at + offset;
                f->late_ms = s->now > f->due_ms ? s->now - f->due_ms : 0;
            }
        }
    }
    was_close(s);
    errno = saved;
    return 0;
}
static int session_init(struct was_session *s, int fd, const struct cp_ip_address *peer,
                        const unsigned char key[32], uint64_t format, was_sink sink, void *context,
                        uint64_t now,
                        enum wac_result (*decode)(struct was_session *, const unsigned char *,
                                                  size_t, unsigned char *, size_t,
                                                  struct wac_packet *)) {
    int type = 0, flags;
    struct sockaddr_storage bound;
    socklen_t n = sizeof(type), bn = sizeof(bound);
    if (!s) {
        if (fd >= 0) {
            close(fd);
        }
        return 0;
    }
    memset(s, 0, sizeof(*s));
    s->operation = "arguments";
    s->socket_flags = s->nonblock_result = s->cloexec_result = -1;
    s->fd = fd;
    s->now = now;
    if (peer) {
        s->peer = *peer;
    }
    s->open_packet = decode;
    s->sink = sink;
    s->context = context;
    if (fd < 0 || !sink || !peer || !cp_ip_valid(peer, 0) ||
        getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &n) || type != SOCK_DGRAM ||
        getsockname(fd, (struct sockaddr *)&bound, &bn)) {
        return fail(s, WAS_ARGUMENT);
    }
    if (peer->version == CP_IP_V4) {
        const struct sockaddr_in *v4 = (const void *)&bound;
        if (bn != sizeof(*v4) || v4->sin_family != AF_INET || !v4->sin_port) {
            return fail(s, WAS_ARGUMENT);
        }
    } else {
        const struct sockaddr_in6 *v6 = (const void *)&bound;
        if (bn != sizeof(*v6) || v6->sin6_family != AF_INET6 || !v6->sin6_port) {
            return fail(s, WAS_ARGUMENT);
        }
    }
    if (decode == open_wireless) {
        if (!wac_init_key(&s->codec, key, format)) {
            return fail(s, WAS_ARGUMENT);
        }
    } else {
        if (!wac_format(format, &s->codec.format)) {
            return fail(s, WAS_ARGUMENT);
        }
        s->pcm_format = format;
        s->codec.wire_format.encoding = WAC_LPCM;
        s->codec.wire_format.rate = s->codec.format.rate;
        s->codec.wire_format.channels = s->codec.format.channels;
    }
    s->operation = "get_flags";
    flags = s->socket_flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return fail(s, WAS_SOCKET);
    }
    s->operation = "set_nonblock";
    s->nonblock_result = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (s->nonblock_result < 0) {
        return fail(s, WAS_SOCKET);
    }
    s->operation = "set_cloexec";
    s->cloexec_result = fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (s->cloexec_result < 0) {
        return fail(s, WAS_SOCKET);
    }
    s->operation = "receive_buffer";
    s->receive_buffer_bytes = WAS_UDP_RECEIVE_BYTES;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &s->receive_buffer_bytes,
                   sizeof(s->receive_buffer_bytes))) {
        return fail(s, WAS_SOCKET);
    }
    n = sizeof(s->receive_buffer_bytes);
    if (getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &s->receive_buffer_bytes, &n)) {
        return fail(s, WAS_SOCKET);
    }
    s->capacity = WAI_STREAM_QUEUE_SLOTS;
    s->media_delay_ms = WAS_MEDIA_DELAY_MS;
    s->operation = "ready";
    return 1;
}
int was_init_key(struct was_session *s, int fd, struct in_addr peer, const unsigned char key[32],
                 uint64_t format, was_sink sink, void *context, uint64_t now) {
    struct cp_ip_address address;
    cp_ip_v4(&address, peer.s_addr);
    return session_init(s, fd, &address, key, format, sink, context, now, open_wireless);
}
int was_init(struct was_session *s, int fd, struct in_addr peer, const unsigned char shared[32],
             uint64_t id, uint64_t format, was_sink sink, void *context, uint64_t now) {
    struct wac_stream codec;
    int rc;
    if (!wac_init(&codec, shared, id, format)) {
        if (fd >= 0) {
            close(fd);
        }
        if (s) {
            memset(s, 0, sizeof(*s));
            s->fd = -1;
            s->operation = "arguments";
            s->error = WAS_ARGUMENT;
        }
        return 0;
    }
    rc = was_init_key(s, fd, peer, codec.key, format, sink, context, now);
    wac_clear(&codec);
    return rc;
}
int was_init_pcm(struct was_session *s, int fd, const struct cp_ip_address *peer, uint64_t format,
                 was_sink sink, void *context, uint64_t now) {
    return session_init(s, fd, peer, NULL, format, sink, context, now, open_pcm);
}
static void receive_packet(struct was_session *s, const unsigned char *wire, size_t n,
                           unsigned port) {
    unsigned i, free_slot = WAS_SLOTS;
    unsigned oldest = WAS_SLOTS;
    struct wac_packet p;
    unsigned char pcm[WAC_MAX_DATAGRAM];
    enum wac_result rc;
    int64_t offset;
    uint32_t proposed_origin;
    if (s->port && port != s->port) {
        s->dropped++;
        return;
    }
    rc = s->open_packet(s, wire, n, pcm, sizeof(pcm), &p);
    if (rc != WAC_OK) {
        s->dropped++;
        if (rc == WAC_AUTH) {
            s->auth_failures++;
        }
        if (rc == WAC_REPLAY) {
            s->replays++;
        }
        crypto_wipe(pcm, sizeof(pcm));
        return;
    }
    /* Unauthenticated RTP sequence bits are diagnostic only, never admission
     * or loss-recovery authority. Skips may be filled by later arrivals. */
    if (s->sequence_seen) {
        unsigned advance = (p.sequence - s->sequence_highest) & WAC_RTP_SEQUENCE_MASK;
        if (advance && advance < WAC_RTP_SEQUENCE_HALF) {
            s->sequence_skips += advance - 1u;
            s->sequence_highest = p.sequence;
        } else if (advance) {
            ++s->sequence_reordered;
        }
    } else {
        s->sequence_seen = 1;
        s->sequence_highest = p.sequence;
    }
    s->received++;
    s->received_bytes += p.bytes;
    if (s->open_packet == open_wireless) {
        s->authenticated++;
        s->authenticated_bytes += p.bytes;
    }
    if (s->codec.wire_format.encoding == WAC_OPUS) {
        p.samples = s->packet_samples ? s->packet_samples(s->context, pcm, p.bytes) : 0;
        if (!p.samples) {
            ++s->dropped;
            return;
        }
    }
    if (!s->port && s->open_packet == open_wireless) {
        s->port = port;
    }
    if (!s->anchored) {
        s->anchored = 1;
        s->origin = p.timestamp;
        s->play_at = s->now + (s->codec.wire_format.encoding == WAC_AAC_LC ? s->media_delay_ms
                                                                           : WAS_DELAY_MS);
    }
    proposed_origin = s->origin;
    offset = difference(p.timestamp, proposed_origin);
    if (offset < 0 && !s->playing &&
        -offset <= (int64_t)s->codec.format.rate * WAS_EARLY_REORDER_MS / WAS_MS_PER_SECOND) {
        proposed_origin = p.timestamp;
        if (s->open_packet == open_wireless) {
            s->origin = proposed_origin;
        }
        offset = 0;
    }
    /* Reject unbounded timestamp jumps; no seek/re-anchor in a live epoch. */
    if (offset < 0 ||
        (uint64_t)offset * WAS_MS_PER_SECOND / s->codec.format.rate >
            (s->now >= s->play_at ? s->now - s->play_at : 0) + WAS_TIMELINE_AHEAD_MS) {
        s->dropped++;
        s->queue_drops++;
        s->timeline_drops++;
        goto done;
    }
    if (s->playing && difference(p.timestamp, s->expected) < 0) {
        s->dropped++;
        s->queue_drops++;
        s->timeline_drops++;
        goto done;
    }
    for (i = 0; i < WAS_SLOTS; i++) {
        if (!s->slots[i].occupied) {
            free_slot = i;
            continue;
        }
        if (p.timestamp == s->slots[i].packet.timestamp) {
            s->dropped++;
            s->queue_drops++;
            s->duplicate_drops++;
            goto done;
        }
        if (s->codec.wire_format.encoding == WAC_OPUS && i + 1u != s->sink_slot &&
            (oldest == WAS_SLOTS ||
             difference(s->slots[i].packet.timestamp, s->slots[oldest].packet.timestamp) < 0)) {
            oldest = i;
        }
    }
    if (free_slot == WAS_SLOTS || s->queued >= s->capacity) {
        s->dropped++;
        s->queue_drops++;
        s->full_drops++;
        /* After a receive stall, a full speech queue must leave room for
         * live arrivals. Never replace a unit the decoder is retrying. */
        if (oldest == WAS_SLOTS ||
            difference(p.timestamp, s->slots[oldest].packet.timestamp) <= 0 ||
            s->now <= s->play_at ||
            s->now - s->play_at <=
                WAS_STALE_MS + (uint64_t)difference(s->slots[oldest].packet.timestamp, s->origin) *
                                   WAS_MS_PER_SECOND / s->codec.format.rate) {
            goto done;
        }
        free_slot = oldest;
        crypto_wipe(&s->slots[free_slot], sizeof(s->slots[free_slot]));
        --s->queued;
    }
    if (s->open_packet == open_pcm) {
        s->origin = proposed_origin;
        pcm_admitted(s, &p);
        if (!s->port) {
            s->port = port;
        }
    }
    s->slots[free_slot].packet = p;
    memcpy(s->slots[free_slot].pcm, pcm, p.bytes);
    s->slots[free_slot].occupied = 1;
    s->queued++;
    s->accepted++;
done:
    crypto_wipe(pcm, sizeof(pcm));
}
int was_set_media_latency(struct was_session *s, unsigned latency_ms) {
    if (!s || s->anchored || s->codec.wire_format.encoding != WAC_AAC_LC ||
        latency_ms > WAI_MEDIA_BUFFER_MAX_MS) {
        return 0;
    }
    s->media_delay_ms = latency_ms ? latency_ms : WAS_MEDIA_DELAY_MS;
    s->capacity =
        (s->media_delay_ms * WAC_MEDIA_RATE + WAC_AAC_FRAME_SAMPLES * WAS_MS_PER_SECOND - 1u) /
            (WAC_AAC_FRAME_SAMPLES * WAS_MS_PER_SECOND) +
        WAI_STREAM_QUEUE_SLOTS;
    return s->capacity <= WAS_SLOTS;
}
/* Compressed media stale rebuffer. The decoder sink is reset first so its PCM
 * queue, driver backlog and AAC history do not bridge the discarded span. The
 * retained units cover at most media_delay_ms ending at the newest arrival,
 * and that newest unit becomes due one media delay from now. */
static int rebuffer_media(struct was_session *s, uint64_t now) {
    struct was_slot *newest = NULL, *head = NULL;
    uint64_t window = (uint64_t)s->media_delay_ms * s->codec.format.rate / WAS_MS_PER_SECOND,
             span_ms;
    unsigned i;
    for (i = 0; i < WAS_SLOTS; ++i) {
        if (s->slots[i].occupied &&
            (!newest || difference(s->slots[i].packet.timestamp, newest->packet.timestamp) > 0)) {
            newest = &s->slots[i];
        }
    }
    if (!newest) {
        return 1;
    }
    if (s->reset_sink && !s->reset_sink(s->context)) {
        s->operation = "media_reset";
        return fail(s, WAS_SINK);
    }
    for (i = 0; i < WAS_SLOTS; ++i) {
        if (s->slots[i].occupied &&
            (uint64_t)difference(newest->packet.timestamp, s->slots[i].packet.timestamp) > window) {
            crypto_wipe(&s->slots[i], sizeof(s->slots[i]));
            s->queued--;
            s->dropped++;
            s->rebuffer_drops++;
        }
    }
    for (i = 0; i < WAS_SLOTS; ++i) {
        if (s->slots[i].occupied &&
            (!head || difference(s->slots[i].packet.timestamp, head->packet.timestamp) < 0)) {
            head = &s->slots[i];
        }
    }
    span_ms = (uint64_t)difference(newest->packet.timestamp, head->packet.timestamp) *
              WAS_MS_PER_SECOND / s->codec.format.rate;
    ++s->rebuffers;
    s->sink_slot = s->playing = 0;
    s->expected = 0;
    s->origin = head->packet.timestamp;
    s->play_at = now + s->media_delay_ms - span_ms;
    return 1;
}
int was_tick(struct was_session *s, uint64_t now) {
    unsigned i, j, receive_budget;
    unsigned char wire[WAC_MAX_DATAGRAM + 1];
    if (!s || s->fd < 0 || s->error != WAS_OK) {
        return 0;
    }
    s->failure.tick_at_ms = now;
    s->failure.tick_gap_ms = now >= s->now ? now - s->now : 0;
    if (now < s->now) {
        s->operation = "clock_backwards";
        return fail(s, WAS_CLOCK);
    }
    if (now - s->now > s->tick_max_ms) {
        s->tick_max_ms = now - s->now;
    }
    s->now = now;
    receive_budget =
        s->codec.wire_format.encoding == WAC_LPCM ? WAI_STREAM_QUEUE_SLOTS : WAS_RECEIVE_BUDGET;
    for (i = 0; i < receive_budget; i++) {
        struct sockaddr_storage peer;
        socklen_t n = sizeof(peer);
        ssize_t got;
        /* A full wired queue must backpressure the socket, not consume and
         * discard the next packet before the sink can release a slot. */
        if (s->open_packet == open_pcm && s->queued >= s->capacity) {
            ++s->receive_backpressure;
            break;
        }
        memset(&peer, 0, sizeof(peer));
        got = recvfrom(s->fd, wire, sizeof(wire), 0, (struct sockaddr *)&peer, &n);
        if (got < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                s->discard_backlog = 0;
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            s->operation = "recvfrom";
            return fail(s, WAS_SOCKET);
        }
        if (s->discard_backlog) {
            /* Audio queued behind a stall/reset is already late. Anchoring on
             * it would keep that delay for the rest of the stream. */
            ++s->rebuffer_drops;
            ++s->dropped;
            continue;
        }
        unsigned port = 0;
        if (peer.ss_family == AF_INET && n == sizeof(struct sockaddr_in)) {
            port = ((const struct sockaddr_in *)(const void *)&peer)->sin_port;
        } else if (peer.ss_family == AF_INET6 && n == sizeof(struct sockaddr_in6)) {
            port = ((const struct sockaddr_in6 *)(const void *)&peer)->sin6_port;
        }
        if (!port || !cp_ip_matches(&s->peer, &peer) || (size_t)got > WAC_MAX_DATAGRAM) {
            s->dropped++;
            continue;
        }
        receive_packet(s, wire, (size_t)got, port);
    }
    if (i == receive_budget) {
        ++s->receive_budget_hits;
    }
    if (!s->anchored || now < s->play_at) {
        return 1;
    }
    for (i = 0; i < WAI_STREAM_QUEUE_SLOTS; i++) {
        struct was_slot *slot = NULL;
        int rc;
        int64_t delta;
        uint64_t due;
        if (s->sink_slot) {
            slot = &s->slots[s->sink_slot - 1u];
        } else {
            for (j = 0; j < WAS_SLOTS; j++) {
                if (s->slots[j].occupied && (!slot || difference(s->slots[j].packet.timestamp,
                                                                 slot->packet.timestamp) < 0)) {
                    slot = &s->slots[j];
                }
            }
        }
        if (!slot) {
            break;
        }
        delta = difference(slot->packet.timestamp, s->origin);
        if (delta < 0) {
            s->operation = "packet_timeline";
            return fail(s, WAS_TIMELINE);
        }
        if (s->playing && difference(slot->packet.timestamp, s->expected) < 0) {
            crypto_wipe(slot, sizeof(*slot));
            s->queued--;
            s->dropped++;
            s->queue_drops++;
            s->timeline_drops++;
            continue;
        }
        due = s->play_at + (uint64_t)delta * WAS_MS_PER_SECOND / s->codec.format.rate;
        /* Decode buffered AAC ahead of presentation. Otherwise a timestamp
         * gap is discovered only after the driver has already run empty. The
         * downstream PCM queue supplies bounded backpressure. */
        if (now < due &&
            !(s->codec.wire_format.encoding == WAC_AAC_LC && due - now <= s->media_delay_ms) &&
            !(s->codec.wire_format.encoding == WAC_OPUS && due - now <= WAS_SPEECH_LEAD_MS)) {
            break;
        }
        if (s->codec.wire_format.encoding == WAC_AAC_LC && s->playing &&
            difference(slot->packet.timestamp, s->expected) > 0) {
            uint64_t missing_due = s->play_at + (uint64_t)difference(s->expected, s->origin) *
                                                    WAS_MS_PER_SECOND / s->codec.format.rate;
            if (now < missing_due && missing_due - now > WAS_MEDIA_GAP_LEAD_MS) {
                break;
            }
        }
        /* Allow short reordered speech units to arrive before committing PLC.
         * Contiguous units still decode immediately to maintain driver lead. */
        if (s->codec.wire_format.encoding == WAC_OPUS && s->playing &&
            difference(slot->packet.timestamp, s->expected) > 0 && now < due) {
            break;
        }
        s->due_ms = due;
        s->late_ms = now > due ? now - due : 0;
        if (s->late_ms > s->late_max_ms) {
            s->late_max_ms = s->late_ms;
        }
        if (s->late_ms > WAS_STALE_MS) {
            if (s->codec.wire_format.encoding == WAC_OPUS) {
                /* Revoke PCM and decoder state together. Keep a short,
                 * contiguous suffix so a burst can prime playback immediately. */
                if (!s->reset_sink || !s->reset_sink(s->context)) {
                    s->operation = "speech_reset";
                    return fail(s, WAS_SINK);
                }
                struct was_slot *newest = slot;
                for (j = 0; j < WAS_SLOTS; ++j) {
                    if (s->slots[j].occupied &&
                        difference(s->slots[j].packet.timestamp, newest->packet.timestamp) > 0) {
                        newest = &s->slots[j];
                    }
                }
                struct was_slot *head = newest;
                uint32_t window = s->codec.format.rate * WAI_START_FRAMES * WAC_AAC_FRAME_SAMPLES /
                                  WAC_MEDIA_RATE;
                for (;;) {
                    struct was_slot *previous = NULL;
                    for (j = 0; j < WAS_SLOTS; ++j) {
                        struct was_slot *candidate = &s->slots[j];
                        uint32_t ts = candidate->packet.timestamp;
                        if (candidate->occupied &&
                            ts + candidate->packet.samples == head->packet.timestamp &&
                            difference(newest->packet.timestamp, ts) > 0 &&
                            (uint64_t)difference(newest->packet.timestamp, ts) <= window) {
                            previous = candidate;
                            break;
                        }
                    }
                    if (!previous) {
                        break;
                    }
                    head = previous;
                }
                ++s->rebuffers;
                for (j = 0; j < WAS_SLOTS; ++j) {
                    if (s->slots[j].occupied &&
                        difference(s->slots[j].packet.timestamp, head->packet.timestamp) < 0) {
                        crypto_wipe(&s->slots[j], sizeof(s->slots[j]));
                        --s->queued;
                        ++s->dropped;
                        ++s->rebuffer_drops;
                    }
                }
                s->sink_slot = s->playing = 0;
                s->origin = head->packet.timestamp;
                s->expected = 0;
                s->play_at = now;
                continue;
            }
            if (s->codec.wire_format.encoding == WAC_LPCM) {
                /* The sink may already own a partial packet. Revoke it and
                 * flush the driver before wiping any borrowed slot. Preserve
                 * source pinning/replay state across the new playout anchor. */
                if (!s->reset_sink) {
                    s->operation = "packet_stale";
                    return fail(s, WAS_STALE);
                }
                if (!s->reset_sink(s->context)) {
                    s->operation = "sink_reset";
                    return fail(s, WAS_SINK);
                }
                ++s->rebuffers;
                s->rebuffer_drops += s->queued;
                s->dropped += s->queued;
                crypto_wipe(s->slots, sizeof(s->slots));
                s->queued = s->sink_slot = s->anchored = s->playing = 0;
                s->origin = s->expected = 0;
                s->play_at = 0;
                /* Drained datagrams are not network loss. */
                s->sequence_seen = 0;
                s->discard_backlog = 1;
                break;
            }
            if (s->codec.wire_format.encoding == WAC_AAC_LC) {
                /* Restore the configured latency from the newest arrival.
                 * Anchoring on the late head kept the whole stall as delay:
                 * with a backlog longer than the buffer, every live packet
                 * then exceeded the admission horizon and playout stopped
                 * for the rest of the epoch. Late backlog is discarded. */
                if (!rebuffer_media(s, now)) {
                    return 0;
                }
                break;
            }
            /* Rebuffer compressed units before stateful decoding after a gap.
             * The helper advances concealment from actual decoded sample counts. */
            s->origin = slot->packet.timestamp;
            s->play_at = now + WAS_DELAY_MS;
            break;
        }
        rc = s->sink(s->context, slot->pcm, slot->packet.bytes, &slot->packet);
        if (rc < 0) {
            s->operation = "sink";
            return fail(s, WAS_SINK);
        }
        if (!rc) {
            /* Arrival order may change the timestamp minimum between ticks.
             * A nonblocking sink must still receive the same borrowed packet
             * until it consumes its retained partial-write state. */
            s->sink_slot = (unsigned)(slot - s->slots) + 1u;
            break;
        }
        s->sink_slot = 0;
        if (s->codec.wire_format.encoding == WAC_LPCM && s->playing &&
            difference(slot->packet.timestamp, s->expected) > 0) {
            s->gap_samples += (uint64_t)difference(slot->packet.timestamp, s->expected);
        }
        s->expected = slot->packet.timestamp + (s->codec.wire_format.encoding == WAC_AAC_LC
                                                    ? WAC_AAC_FRAME_SAMPLES
                                                    : (uint32_t)slot->packet.samples);
        s->playing = 1;
        crypto_wipe(slot, sizeof(*slot));
        s->queued--;
        s->delivered++;
    }
    return 1;
}
