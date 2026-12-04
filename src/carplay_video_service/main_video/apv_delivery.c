#include "apv_delivery.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static uint64_t delivery_age(const struct wsl_live *s) {
    uint64_t at = s->ages[s->age_head].at;
    if (at < s->ready_at)
        at = s->ready_at;
    return s->ready && s->used && s->age_count && s->now >= at ? s->now - at : 0;
}
static int stop(struct wsl_live *s, enum wsl_error error) {
    if (error != WSL_OK && s->error == WSL_OK) {
        s->failure_at = s->now;
        s->failure_queued_bytes = s->used;
        s->failure_delivery_age_ms = delivery_age(s);
        if (s->used && s->age_count && s->now >= s->ages[s->age_head].at)
            s->failure_oldest_age_ms = s->now - s->ages[s->age_head].at;
    }
    if (s->fd >= 0) {
        shutdown(s->fd, SHUT_RDWR);
        close(s->fd);
        s->fd = -1;
    }
    if (s->queue) {
        crypto_wipe(s->queue, s->capacity);
        free(s->queue);
        s->queue = NULL;
    }
    s->used = s->head = 0;
    s->error = error;
    return 0;
}
void wsl_close(struct wsl_live *s) {
    if (s)
        stop(s, s->error);
}
int wsl_finish(struct wsl_live *s) {
    if (!s || s->fd < 0)
        return 0;
    s->finishing = 1;
    if (!s->used)
        stop(s, WSL_OK);
    return 1;
}
int wsl_init(struct wsl_live *s, int fd, size_t capacity, uint64_t now) {
    int flags;
    if (!s) {
        if (fd >= 0)
            close(fd);
        return 0;
    }
    memset(s, 0, sizeof(*s));
    s->fd = fd;
    s->now = s->opened = now;
    s->capacity = capacity;
    if (fd < 0 || !capacity || capacity > WSL_LIMIT)
        return stop(s, WSL_ARGUMENT);
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
        return stop(s, WSL_IO);
#ifdef SO_NOSIGPIPE
    {
        int one = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)))
            return stop(s, WSL_IO);
    }
#elif !defined(MSG_NOSIGNAL)
    /* Do not change a process-global SIGPIPE disposition from this module. */
    return stop(s, WSL_IO);
#endif
    s->queue = malloc(capacity);
    if (!s->queue)
        return stop(s, WSL_IO);
    return 1;
}
int wsl_sink(void *context, const unsigned char *p, size_t n) {
    struct wsl_live *s = context;
    size_t tail, first;
    unsigned slot;
    if (!s || s->fd < 0)
        return 0;
    if (s->finishing || (!p && n))
        return stop(s, WSL_ARGUMENT);
    if (n > s->capacity - s->used)
        return stop(s, WSL_OVERFLOW);
    if (!n)
        return 1;
    slot = (s->age_head + s->age_count - 1) % 64;
    if (!s->age_count || s->ages[slot].at != s->now) {
        if (s->age_count == 64)
            return stop(s, WSL_OVERFLOW);
        slot = (s->age_head + s->age_count++) % 64;
        s->ages[slot].bytes = 0;
        s->ages[slot].at = s->now;
    }
    s->ages[slot].bytes += n;
    tail = (s->head + s->used) % s->capacity;
    first = s->capacity - tail;
    if (first > n)
        first = n;
    memcpy(s->queue + tail, p, first);
    memcpy(s->queue, p + first, n - first);
    s->used += n;
    return 1;
}
size_t wsl_discard_aged_startup(struct wsl_live *s, uint64_t replay_limit_ms) {
    if (s->ready || s->finishing || !s->used || !s->age_count ||
        s->now - s->ages[s->age_head].at < replay_limit_ms) {
        return 0;
    }
    size_t discarded = s->used;
    /* No write is possible before ready, so the startup queue starts at zero. */
    crypto_wipe(s->queue, s->used);
    s->used = s->head = 0;
    s->age_count = s->age_head = 0;
    return discarded;
}
int wsl_pump_before_ready(struct wsl_live *s, uint64_t now, wsl_before_ready prepare, void *arg) {
    unsigned char commands[16];
    ssize_t n;
    size_t i, bytes;
    int flags = 0;
    if (!s || s->fd < 0)
        return 0;
    if (now < s->now)
        return stop(s, WSL_CLOCK);
    s->now = now;
    if (!s->ready && now - s->opened >= WSL_READY_MS)
        return stop(s, WSL_READY_TIMEOUT);
    n = recv(s->fd, commands, sizeof(commands), 0);
    if (!n)
        return stop(s, WSL_CLOSED);
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        return stop(s, WSL_IO);
    if (n > 0)
        for (i = 0; i < (size_t)n; i++) {
            if (commands[i] != 'R' || s->ready)
                return stop(s, WSL_PROTOCOL);
            if (prepare && !prepare(arg)) {
                return s->error == WSL_OK ? stop(s, WSL_PROTOCOL) : 0;
            }
            s->ready = 1;
            s->ready_at = now;
        }
    if (!s->ready) {
        if (now - s->opened >= WSL_READY_MS)
            return stop(s, WSL_READY_TIMEOUT);
        return 1;
    }
    if (!s->used)
        return 1;
    if (delivery_age(s) >= WSL_AGE_MS)
        return stop(s, WSL_STALE);
    bytes = s->capacity - s->head;
    if (bytes > s->used)
        bytes = s->used;
    if (bytes > 65536)
        bytes = 65536;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    n = send(s->fd, s->queue + s->head, bytes, flags);
    if (n > 0) {
        size_t left = (size_t)n;
        s->head = (s->head + left) % s->capacity;
        s->used -= left;
        while (left) {
            size_t take = s->ages[s->age_head].bytes;
            if (take > left)
                take = left;
            s->ages[s->age_head].bytes -= take;
            left -= take;
            if (!s->ages[s->age_head].bytes) {
                s->age_head = (s->age_head + 1) % 64;
                s->age_count--;
            }
        }
        if (!s->used && s->finishing)
            stop(s, WSL_OK);
        return 1;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 1;
    return stop(s, WSL_IO);
}
