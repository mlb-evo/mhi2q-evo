#include <time.h>
#include "log.h"
#include "media.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
static uint32_t be(const uint8_t *p, unsigned n) {
    uint32_t v = 0;
    while (n--)
        v = (v << 8) | *p++;
    return v;
}
int vp_stream_open(VPStream *s, const char *path) {
    memset(s, 0, sizeof(*s));
    s->file = fopen(path, "rb");
    if (!s->file)
        return -1;
    struct stat st;
    uint8_t h[8];
    if (fstat(fileno(s->file), &st) || !S_ISREG(st.st_mode) || st.st_size < 8 ||
        (uint64_t)st.st_size > VP_LIMIT || fread(h, 1, 8, s->file) != 8 ||
        memcmp(h, "APV1\0\0\0\0", 8)) {
        vp_stream_close(s);
        return -1;
    }
    s->remaining = (size_t)st.st_size - 8;
    return 0;
}
int vp_stream_from_fd(VPStream *s, int fd) {
    struct sockaddr_storage local, peer;
    socklen_t local_n = sizeof(local), peer_n = sizeof(peer), type_n;
    int type = 0, flags, fdflags;
    memset(s, 0, sizeof(*s));
    s->fd = fd;
    s->live = 1;
    type_n = sizeof(type);
    if (fd < 0 || getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_n) || type != SOCK_STREAM ||
        getsockname(fd, (struct sockaddr *)&local, &local_n) || local.ss_family != AF_UNIX ||
        getpeername(fd, (struct sockaddr *)&peer, &peer_n) || peer.ss_family != AF_UNIX)
        goto fail;
    flags = fcntl(fd, F_GETFL, 0);
    fdflags = fcntl(fd, F_GETFD, 0);
    if (flags < 0 || fdflags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) ||
        fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC))
        goto fail;
#ifdef SO_NOSIGPIPE
    {
        int one = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)))
            goto fail;
    }
#endif
    s->pending = malloc(VP_LIMIT + 8);
    if (!s->pending)
        goto fail;
    s->want = 8;
    s->remaining = 1;
    vp_log("VP source-connected transport=inherited-unix\n");
    return 0;
fail:
    vp_stream_close(s);
    return -1;
}
int vp_stream_live(VPStream *s, const char *endpoint) {
    const char *stage = "endpoint-open";
    memset(s, 0, sizeof(*s));
    s->fd = -1;
    s->live = 1;
    FILE *f = fopen(endpoint, "r");
    if (!f)
        goto fail;
    char target[128] = {0};
    size_t n = fread(target, 1, sizeof(target) - 1, f);
    int extra = fgetc(f), bad = ferror(f);
    fclose(f);
    stage = "endpoint-format";
    if (!n || extra != EOF || bad || strlen(target) != n) {
        errno = EINVAL;
        goto fail;
    }
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    if (strncmp(target, "/tmp/apalt-live-", 15) || n >= sizeof(a.sun_path)) {
        errno = EINVAL;
        goto fail;
    }
    s->view_supported = !strncmp(target, "/tmp/apalt-live-v2-", strlen("/tmp/apalt-live-v2-"));
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, target);
    stage = "allocate";
    s->pending = malloc(VP_LIMIT + 8);
    if (!s->pending)
        goto fail;
    stage = "socket";
    s->fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s->fd < 0)
        goto fail;
#ifdef SO_NOSIGPIPE
    {
        int one = 1;
        setsockopt(s->fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    }
#endif
    stage = "nonblocking";
    int flags = fcntl(s->fd, F_GETFL, 0);
    if (flags < 0 || fcntl(s->fd, F_SETFL, flags | O_NONBLOCK) < 0)
        goto fail;
    stage = "connect";
    if (connect(s->fd, (struct sockaddr *)&a, sizeof(a))) {
        if (errno != EINPROGRESS && errno != EALREADY)
            goto fail;
        struct pollfd p = {s->fd, POLLOUT, 0};
        int ready = poll(&p, 1, 250);
        if (ready <= 0) {
            if (!ready)
                errno = ETIMEDOUT;
            goto fail;
        }
        int error = 0;
        socklen_t len = sizeof(error);
        if (getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &error, &len))
            goto fail;
        if (error) {
            errno = error;
            goto fail;
        }
    }
    s->want = 8;
    s->remaining = 1;
    vp_log("VP source-connected transport=unix\n");
    return 0;
fail : {
    int error = errno;
    /* Retry loop should log only a changed failure, not 100 identical lines. */
    static int last_error;
    static const char *last_stage;
    if (last_stage != stage || last_error != error) {
        vp_log("VP source-connect-failed stage=%s errno=%d (%s)\n", stage, error, strerror(error));
        last_stage = stage;
        last_error = error;
    }
    vp_stream_close(s);
    errno = error;
    return -1;
}
}
int vp_stream_view(VPStream *s, int mode) {
    if (!s->live || !s->ready_sent || !s->view_supported || mode < 0 || mode > 2 ||
        s->view_sent == mode + 1)
        return 0;
    char byte = mode == 2 ? 'C' : mode ? 'S' : 'F';
#ifdef MSG_NOSIGNAL
    int flags = MSG_NOSIGNAL;
#else
    int flags = 0;
#endif
    ssize_t n = send(s->fd, &byte, 1, flags);
    if (n == 1) {
        s->view_sent = mode + 1;
        struct timespec stamp;
        clock_gettime(CLOCK_MONOTONIC, &stamp);
        vp_log("VP view-request mode=%d mono=%.3f\n", mode, stamp.tv_sec + stamp.tv_nsec / 1e9);
        return 0;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 0;
    return -1;
}
void vp_stream_close(VPStream *s) {
    if (s->file)
        fclose(s->file);
    if (s->live && s->fd >= 0)
        close(s->fd);
    free(s->pending);
    free(s->config);
    free(s->result);
    memset(s, 0, sizeof(*s));
}
static int record_geometry(const uint8_t *h) {
    unsigned width = (unsigned)h[1] | (unsigned)h[2] << 8;
    return (!width && !h[3]) || (h[0] == 0 && h[3] == 1 && (width == 600 || width == 1440));
}
static int live_record(VPStream *s) {
    /* Signal only when graphics/OMX are initialized and consumption can start. */
    if (!s->ready_sent) {
#ifdef MSG_NOSIGNAL
        int flags = MSG_NOSIGNAL;
#else
        int flags = 0;
#endif
        ssize_t n = send(s->fd, "R", 1, flags);
        if (n != 1)
            return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 3 : -1;
        s->ready_sent = 1;
    }
    for (;;) {
        ssize_t n = recv(s->fd, s->pending + s->have, s->want - s->have, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return errno == EAGAIN || errno == EWOULDBLOCK ? 3 : -1;
        }
        if (!n)
            return s->have ? -1 : 2;
        s->have += (size_t)n;
        if (s->have < s->want)
            continue;
        if (s->remaining) {
            if (memcmp(s->pending, "APV1\0\0\0\0", 8))
                return -1;
            s->remaining = 0;
            s->have = 0;
            continue;
        }
        if (s->want == 8) {
            const uint8_t *h = s->pending;
            size_t size =
                (size_t)h[4] | (size_t)h[5] << 8 | (size_t)h[6] << 16 | (size_t)h[7] << 24;
            if (h[0] > 1 || !record_geometry(h) || !size || size > VP_LIMIT)
                return -1;
            s->want = 8 + size;
            continue;
        }
        return 0;
    }
}
static int append(uint8_t *out, size_t cap, size_t *used, const uint8_t *p, size_t n) {
    if (n > cap || *used > cap - n || cap - *used - n < 4)
        return -1;
    memcpy(out + *used, "\0\0\0\1", 4);
    memcpy(out + *used + 4, p, n);
    *used += n + 4;
    return 0;
}
int vp_stream_next(VPStream *s, uint8_t **out, size_t *size) {
    *out = NULL;
    *size = 0;
    if (s->deferred_frame) {
        *out = s->deferred_frame;
        *size = s->deferred_size;
        s->deferred_frame = NULL;
        s->deferred_size = 0;
        return 0;
    }
    uint8_t h[8];
    size_t n;
    if (s->live) {
        int status = live_record(s);
        if (status)
            return status;
        memcpy(h, s->pending, 8);
        n = s->want - 8;
    } else {
        if (!s->remaining)
            return 2;
        if (s->remaining < 8 || fread(h, 1, 8, s->file) != 8)
            return -1;
        s->remaining -= 8;
        n = (size_t)h[4] | (size_t)h[5] << 8 | (size_t)h[6] << 16 | (size_t)h[7] << 24;
        if (h[0] > 1 || !record_geometry(h) || !n || n > s->remaining)
            return -1;
    }
    /* One conversion buffer per stream; live input is parsed in-place from
     * pending. Neither buffer is overwritten until the caller asks for more. */
    if (!s->result)
        s->result = malloc(VP_LIMIT);
    if (!s->live && !s->pending)
        s->pending = malloc(VP_LIMIT);
    uint8_t *body = s->live ? s->pending + 8 : s->pending, *result = s->result;
    size_t o = 0, used = 0;
    if (!body || !result || n > VP_LIMIT)
        goto fail;
    if (s->live) {
        s->have = 0;
        s->want = 8;
    } else {
        if (fread(body, 1, n, s->file) != n)
            goto fail;
        s->remaining -= n;
    }
    if (h[0] == 1) {
        s->nal_size = 0;
        if (n >= 8 && !memcmp(body + 4, "avcC", 4)) {
            if (be(body, 4) != n)
                goto fail;
            o = 8;
        }
        if (n - o < 7 || body[o] != 1)
            goto fail;
        unsigned width = (body[o + 4] & 3) + 1, count = body[o + 5] & 31;
        if (width == 3 || !count)
            goto fail;
        o += 6;
        for (unsigned group = 0; group < 2; ++group) {
            for (unsigned j = 0; j < count; ++j) {
                if (n - o < 2)
                    goto fail;
                size_t k = be(body + o, 2);
                o += 2;
                if (!k || k > n - o || (body[o] & 0x80) || (body[o] & 31) != (group ? 8u : 7u) ||
                    append(result, VP_LIMIT, &used, body + o, k))
                    goto fail;
                o += k;
            }
            if (!group) {
                if (o >= n || !(count = body[o++]))
                    goto fail;
            }
        }
        /* Ignore the same trailing metadata accepted by the stock P5092 parser. */
        s->nal_size = width;
    } else {
        if (!s->nal_size)
            goto fail;
        while (o < n) {
            if (n - o < s->nal_size)
                goto fail;
            size_t k = be(body + o, s->nal_size);
            o += s->nal_size;
            if (!k || k > n - o || (body[o] & 0x80) || !(body[o] & 31) || (body[o] & 31) > 23 ||
                append(result, VP_LIMIT, &used, body + o, k))
                goto fail;
            o += k;
        }
        s->area_width = (unsigned)h[1] | (unsigned)h[2] << 8;
        ++s->frames;
    }
    if (s->live && h[0] == 1) {
        /* forceKeyFrame can resend SPS/PPS twice. Coalesce startup configs;
         * repeated metadata must not become repeated OMX CODECCONFIG buffers. */
        int same = s->config && s->config_size == used && !memcmp(s->config, result, used);
        if (s->config_sent && !same) {
            vp_log("VP codec-change unsupported requires-decoder-restart\n");
            goto fail;
        }
        if (!same) {
            uint8_t *config = realloc(s->config, used);
            if (!config)
                goto fail;
            s->config = config;
            memcpy(s->config, result, used);
            s->config_size = used;
        }
        vp_log("VP codec-config %s bytes=%u\n", s->config_sent ? "repeat-skipped" : "staged",
               (unsigned)used);
        return 3;
    }
    if (s->live && h[0] == 0 && !s->config_sent) {
        if (!s->config || !s->config_size)
            goto fail;
        s->deferred_frame = result;
        s->deferred_size = used;
        s->config_sent = 1;
        *out = s->config;
        *size = s->config_size;
        vp_log("VP codec-config submit-once bytes=%u\n", (unsigned)*size);
        return 1;
    }
    *out = result;
    *size = used;
    return h[0];
fail:
    return -1;
}
