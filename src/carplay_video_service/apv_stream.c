/* Bounded local APV1 delivery. The receiver never waits for socket writability.
 * Slow consumers are disconnected; no bytes/frames are silently omitted from
 * an active stream. Reconnection starts with config and a new IDR. */
#include "apv_stream.h"
#include "media_log.h"
#include <sys/socket.h>
#include <poll.h>
#include <time.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define VS_APV_STREAM_LIMIT_BYTES CV_FRAME_LIMIT
#define VS_APV_STREAM_LIMIT_RECORDS 16u
#define VS_APV_STREAM_MAX_AGE_SECONDS 0.5
/* Local diagnostic cadence of the APALT cadence line (rates are per window). */
#define VS_APV_METRICS_INTERVAL_SECONDS 30.0
static double stream_now_seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
typedef struct Packet {
    struct Packet *next;
    size_t size, offset;
    double at;
    uint8_t bytes[1];
} Packet;
struct VSAPVStream {
    pthread_mutex_t lock;
    pthread_t thread;
    int wake[2], client, reset, need_idr, ready;
    const char *reset_reason;
    int reset_errno;
    unsigned header_sent;
    uint8_t *config;
    size_t config_size, queued;
    unsigned area_width, attachment;
    unsigned records, requests;
    double request_at;
    /* Validated video payloads before the decoder's input-buffer backpressure.
     * Delivery means written to the local socket, not consumed by OMX. */
    double metrics_at, source_at, source_gap_max, delivery_age_max;
    uint64_t received_frames, accepted_frames, delivered_frames, gated_frames;
    int source_seen;
    void (*send_media_command)(void *, int);
    void *command_context;
    Packet *head, *tail;
};
/* All counters and queue observations are protected by l->lock. */
static void sample_delivery(VSAPVStream *l, double at) {
    if (!l->source_seen || at - l->metrics_at < VS_APV_METRICS_INTERVAL_SECONDS) {
        return;
    }
    double elapsed = at - l->metrics_at;
    double oldest_ms = l->head ? (at - l->head->at) * 1000 : 0;
    cp_log_printf("APALT cadence interval-end=%.3f window-s=%.3f attachment=%u "
                  "fps-received=%.1f fps-enqueued=%.1f fps-delivered=%.1f "
                  "received=%llu enqueued=%llu delivered=%llu gated=%llu "
                  "source-gap-max-ms=%.2f delivery-age-max-ms=%.2f "
                  "queue-oldest-ms=%.2f queued-records=%u queued-bytes=%zu\n",
                  at, elapsed, l->attachment, l->received_frames / elapsed,
                  l->accepted_frames / elapsed, l->delivered_frames / elapsed,
                  (unsigned long long)l->received_frames, (unsigned long long)l->accepted_frames,
                  (unsigned long long)l->delivered_frames, (unsigned long long)l->gated_frames,
                  l->source_gap_max * 1000, l->delivery_age_max * 1000, oldest_ms, l->records,
                  l->queued);
    l->metrics_at = at;
    l->received_frames = l->accepted_frames = l->delivered_frames = l->gated_frames = 0;
    l->source_gap_max = l->delivery_age_max = 0;
}
static void delivered_packet(VSAPVStream *l, const Packet *p, double at) {
    if (p->bytes[CV_APV_KIND_OFFSET] == CV_FRAME_VIDEO) {
        ++l->delivered_frames;
        double age = at - p->at;
        if (age > l->delivery_age_max) {
            l->delivery_age_max = age;
        }
    }
}
static void clear_queue(VSAPVStream *l) {
    while (l->head) {
        Packet *p = l->head;
        l->head = p->next;
        free(p);
    }
    l->tail = NULL;
    l->queued = 0;
    l->records = 0;
}
static int enqueue(VSAPVStream *l, unsigned opcode, const uint8_t *body, size_t n) {
    if (n > VS_APV_STREAM_LIMIT_BYTES - CV_APV_HEADER_BYTES ||
        l->queued > VS_APV_STREAM_LIMIT_BYTES - n - CV_APV_HEADER_BYTES) {
        l->reset_reason = "byte-limit";
        return -1;
    }
    if (l->records == VS_APV_STREAM_LIMIT_RECORDS) {
        l->reset_reason = "record-limit";
        return -1;
    }
    Packet *p = malloc(sizeof(*p) + n + CV_APV_HEADER_BYTES - 1);
    if (!p) {
        l->reset_reason = "packet-allocation";
        l->reset_errno = errno;
        return -1;
    }
    p->at = stream_now_seconds();
    p->next = NULL;
    p->size = n + CV_APV_HEADER_BYTES;
    p->offset = 0;
    memset(p->bytes, 0, CV_APV_HEADER_BYTES);
    p->bytes[CV_APV_KIND_OFFSET] = (uint8_t)opcode;
    for (unsigned i = 0; i < CV_APV_LENGTH_BYTES; ++i)
        p->bytes[CV_APV_LENGTH_OFFSET + i] = (uint8_t)(n >> (8 * i));
    /* Frame extension: LE width in bytes 1..2, tag 1 in byte 3. */
    if (opcode == CV_FRAME_VIDEO && l->area_width) {
        p->bytes[CV_APV_AREA_OFFSET] = (uint8_t)l->area_width;
        p->bytes[CV_APV_AREA_OFFSET + 1] = (uint8_t)(l->area_width >> 8);
        p->bytes[CV_APV_EXTENSION_OFFSET] = CV_APV_AREA_EXTENSION;
    }
    memcpy(p->bytes + CV_APV_HEADER_BYTES, body, n);
    if (l->tail)
        l->tail->next = p;
    else
        l->head = p;
    l->tail = p;
    l->queued += p->size;
    ++l->records;
    return 0;
}
static void notify_worker(VSAPVStream *l) {
    char b = 1;
    (void)write(l->wake[1], &b, 1);
}
/* Compare the validated AVC configuration, including NAL length framing.
 * A repeated parameter set does not itself invalidate decoded references.
 * Ignore only the opaque suffix also ignored by the stock/decoder parser. */
static size_t avc_prefix(const uint8_t **data, size_t n) {
    const uint8_t *p = *data;
    if (n >= 8 && !memcmp(p + 4, "avcC", 4)) {
        uint32_t box = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        if (box != n)
            return 0;
        p += 8;
        n -= 8;
    }
    if (n < 7 || p[0] != 1 || (p[4] & 0xfc) != 0xfc || (p[4] & 3) == 2 || (p[5] & 0xe0) != 0xe0)
        return 0;
    size_t at = 6;
    unsigned count = p[5] & 31;
    if (!count)
        return 0;
    for (unsigned group = 0; group < 2; ++group) {
        for (unsigned j = 0; j < count; ++j) {
            if (n - at < 2)
                return 0;
            size_t bytes = (size_t)p[at] << 8 | p[at + 1];
            at += 2;
            if (!bytes || bytes > n - at || (p[at] & 0x80) || (p[at] & 31) != (group ? 8u : 7u))
                return 0;
            at += bytes;
        }
        if (!group) {
            if (at >= n || !(count = p[at++]))
                return 0;
        }
    }
    *data = p;
    return at;
}
static int same_avc(const uint8_t *a, size_t an, const uint8_t *b, size_t bn) {
    if (!a || !b)
        return 0;
    size_t al = avc_prefix(&a, an), bl = avc_prefix(&b, bn);
    return al && al == bl && !memcmp(a, b, al);
}
void vs_apv_stream_set_view_width(VSAPVStream *l, unsigned width) {
    if (!l)
        return;
    pthread_mutex_lock(&l->lock);
    l->area_width = (width == 600 || width == 1440) ? width : 0;
    pthread_mutex_unlock(&l->lock);
}
void vs_apv_stream_set_config(VSAPVStream *l, const uint8_t *body, size_t n) {
    if (!l || !body || !n || n > CV_CONFIG_LIMIT)
        return;
    uint8_t *copy = malloc(n);
    if (!copy) {
        pthread_mutex_lock(&l->lock);
        free(l->config);
        l->config = NULL;
        l->config_size = 0;
        l->reset_reason = "config-allocation";
        l->reset_errno = errno;
        l->reset = 1;
        pthread_mutex_unlock(&l->lock);
        notify_worker(l);
        return;
    }
    memcpy(copy, body, n);
    pthread_mutex_lock(&l->lock);
    int repeated = same_avc(l->config, l->config_size, body, n);
    free(l->config);
    l->config = copy;
    l->config_size = n;
    if (!repeated)
        l->need_idr = 1;
    LOG_WARN("APALT", "live-config repeated-avc=%d idr-gate=%d mono=%.3f", repeated, l->need_idr,
             stream_now_seconds());
    if (l->client >= 0 && l->ready && !l->reset && enqueue(l, CV_FRAME_CONFIG, body, n))
        l->reset = 1;
    pthread_mutex_unlock(&l->lock);
    notify_worker(l);
}
void vs_apv_stream_send_frame(VSAPVStream *l, const uint8_t *body, size_t n, int idr) {
    if (!l) {
        return;
    }
    pthread_mutex_lock(&l->lock);
    double at = stream_now_seconds();
    if (!l->source_seen) {
        l->metrics_at = at;
        l->source_seen = 1;
    } else if (at - l->source_at > l->source_gap_max) {
        l->source_gap_max = at - l->source_at;
    }
    l->source_at = at;
    ++l->received_frames;
    if (l->client >= 0 && l->ready && l->config && !l->reset && (!l->need_idr || idr)) {
        if (l->need_idr) {
            LOG_WARN("APALT", "live-idr accepted");
        }
        /* Retry budget belongs to one IDR wait, not the client's lifetime.
         * Repeated configs while waiting must not replenish it; a delivered
         * IDR completes recovery and allows the next view change to recover. */
        if (l->need_idr) {
            l->requests = 0;
            l->request_at = 0;
        }
        l->need_idr = 0;
        if (enqueue(l, CV_FRAME_VIDEO, body, n)) {
            l->reset = 1;
            ++l->gated_frames;
        } else {
            ++l->accepted_frames;
        }
    } else {
        ++l->gated_frames;
    }
    pthread_mutex_unlock(&l->lock);
    notify_worker(l);
}
static void reset_client(VSAPVStream *l) {
    if (l->client >= 0)
        close(l->client);
    l->client = -1;
    l->header_sent = 0;
    l->ready = 0;
    clear_queue(l);
    l->need_idr = 1;
    l->reset = 0;
    l->reset_reason = NULL;
    l->reset_errno = 0;
    l->requests = 0;
    l->request_at = 0;
}
static void *send_loop(void *context) {
    VSAPVStream *l = context;
    for (;;) {
        pthread_mutex_lock(&l->lock);
        sample_delivery(l, stream_now_seconds());
        if (l->client >= 0 && l->head &&
            stream_now_seconds() - l->head->at > VS_APV_STREAM_MAX_AGE_SECONDS) {
            LOG_WARN("APALT", "live-stale queue-age-ms=%.0f disconnect=1",
                     (stream_now_seconds() - l->head->at) * 1000);
            if (!l->reset)
                l->reset_reason = "queue-age";
            l->reset = 1;
        }
        if (l->reset) {
            LOG_WARN("APALT",
                     "live-reset reason=%s errno=%d queued-bytes=%zu records=%u "
                     "byte-limit=%u record-limit=%u mono=%.3f",
                     l->reset_reason ? l->reset_reason : "unknown", l->reset_errno, l->queued,
                     l->records, VS_APV_STREAM_LIMIT_BYTES, VS_APV_STREAM_LIMIT_RECORDS,
                     stream_now_seconds());
            reset_client(l);
        }
        int request = l->client >= 0 && l->ready && l->need_idr && l->requests < 3 &&
                      stream_now_seconds() - l->request_at >= 1;
        if (request) {
            ++l->requests;
            l->request_at = stream_now_seconds();
        }
        unsigned attachment = l->attachment;
        struct pollfd f[2] = {{l->wake[0], POLLIN, 0}, {l->client, 0, 0}};
        f[1].events =
            POLLIN |
            (l->client >= 0 && (l->head || l->header_sent < CV_APV_HEADER_BYTES) ? POLLOUT : 0);
        pthread_mutex_unlock(&l->lock);
        if (request && l->send_media_command)
            l->send_media_command(l->command_context, -1);
        int ready = poll(f, 2, 100);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0)
            break;
        if (f[0].revents) {
            char bytes[128];
            ssize_t n = read(l->wake[0], bytes, sizeof(bytes));
            if (n < 0 && (errno == EINTR || errno == EAGAIN))
                continue;
            if (n <= 0)
                break;
        }
        int view = -1;
        pthread_mutex_lock(&l->lock);
        if (l->reset || attachment != l->attachment) {
            pthread_mutex_unlock(&l->lock);
            continue;
        }
        if (l->client >= 0 && f[1].fd == l->client) {
            if (f[1].revents & (POLLERR | POLLHUP | POLLNVAL))
                reset_client(l);
            else if (f[1].revents & POLLIN) {
                char byte;
                ssize_t n = recv(l->client, &byte, 1, 0);
                if (n == 1 && byte == 'R' && !l->ready) {
                    l->ready = 1;
                    if (l->config && enqueue(l, CV_FRAME_CONFIG, l->config, l->config_size))
                        l->reset = 1;
                    LOG_WARN("APALT", "live-client ready fresh-idr=1");
                } else if (n == 1 && l->ready && (byte == 'F' || byte == 'S' || byte == 'C')) {
                    view = byte == 'C' ? 2 : byte == 'S';
                } else if (n >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
                    reset_client(l);
            } else if (f[1].revents & POLLOUT) {
                const uint8_t *data;
                size_t size;
                if (l->header_sent < CV_APV_HEADER_BYTES) {
                    data = (const uint8_t *)CV_APV_MAGIC + l->header_sent;
                    size = CV_APV_HEADER_BYTES - (size_t)l->header_sent;
                } else if (l->head) {
                    data = l->head->bytes + l->head->offset;
                    size = l->head->size - l->head->offset;
                } else {
                    pthread_mutex_unlock(&l->lock);
                    continue;
                }
                ssize_t n = send(l->client, data, size, MSG_NOSIGNAL);
                if (n > 0) {
                    if (l->header_sent < CV_APV_HEADER_BYTES)
                        l->header_sent += (unsigned)n;
                    else {
                        Packet *p = l->head;
                        p->offset += (size_t)n;
                        if (p->offset == p->size) {
                            delivered_packet(l, p, stream_now_seconds());
                            l->head = p->next;
                            if (!l->head)
                                l->tail = NULL;
                            l->queued -= p->size;
                            --l->records;
                            free(p);
                        }
                    }
                } else if (n == 0 || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK))
                    reset_client(l);
            }
        }
        pthread_mutex_unlock(&l->lock);
        if (view >= 0 && l->send_media_command)
            l->send_media_command(l->command_context, view);
    }
    return NULL;
}
VSAPVStream *vs_apv_stream_open(void (*request)(void *, int), void *context) {
    VSAPVStream *l = calloc(1, sizeof(*l));
    if (!l)
        return NULL;
    l->client = l->wake[0] = l->wake[1] = -1;
    l->send_media_command = request;
    l->command_context = context;
    l->need_idr = 1;
    if (pthread_mutex_init(&l->lock, NULL)) {
        free(l);
        return NULL;
    }
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, l->wake))
        goto failed;
    for (unsigned i = 0; i < 2; i++) {
        int flags = fcntl(l->wake[i], F_GETFL, 0);
        if (flags < 0 || fcntl(l->wake[i], F_SETFL, flags | O_NONBLOCK) < 0 ||
            fcntl(l->wake[i], F_SETFD, FD_CLOEXEC) < 0) {
            goto failed;
        }
    }
    if (pthread_create(&l->thread, NULL, send_loop, l))
        goto failed;
    return l;
failed:
    if (l->wake[0] >= 0)
        close(l->wake[0]);
    if (l->wake[1] >= 0)
        close(l->wake[1]);
    pthread_mutex_destroy(&l->lock);
    free(l);
    return NULL;
}
int vs_apv_stream_attach_decoder(VSAPVStream *l, int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (!l || flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        close(fd);
        return -1;
    }
#ifdef SO_NOSIGPIPE
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one))) {
        close(fd);
        return -1;
    }
#endif
    pthread_mutex_lock(&l->lock);
    reset_client(l);
    l->client = fd;
    ++l->attachment;
    pthread_mutex_unlock(&l->lock);
    notify_worker(l);
    return 0;
}
void vs_apv_stream_close(VSAPVStream *l) {
    if (!l)
        return;
    shutdown(l->wake[1], SHUT_RDWR);
    pthread_join(l->thread, NULL);
    if (l->client >= 0)
        close(l->client);
    close(l->wake[0]);
    close(l->wake[1]);
    clear_queue(l);
    free(l->config);
    pthread_mutex_destroy(&l->lock);
    free(l);
}
