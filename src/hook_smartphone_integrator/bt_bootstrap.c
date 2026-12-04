#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#include "bt_bootstrap.h"
#include "../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
enum { SI_BT_QUEUE_MESSAGES = 1, SI_BT_QUEUE_SLOTS = SI_BT_QUEUE_MESSAGES + 1, SI_BT_POLL_MS = 20 };
struct si_bt_bootstrap {
    pthread_t owner, worker;
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    int listener;
    int (*wake)(void *);
    void *context;
    uid_t uid;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    dev_t device;
    ino_t inode;
    struct si_bt_event events[SI_BT_QUEUE_SLOTS];
    unsigned head, count, valid, offered, accept, stopped, joining, joined;
    uint64_t counter, listener_version;
    unsigned listener_pending, listener_ready;
    struct cp_bt_listener listener_status;
    struct si_bt_source source;
};
static int on_si(struct si_bt_bootstrap *s) {
    return s && pthread_equal(s->owner, pthread_self());
}
static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return 0;
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static int flags(int fd) {
    int value = fcntl(fd, F_GETFL, 0);
    if (value < 0 || fcntl(fd, F_SETFL, value | O_NONBLOCK) < 0)
        return 0;
    value = fcntl(fd, F_GETFD, 0);
    return value >= 0 && fcntl(fd, F_SETFD, value | FD_CLOEXEC) >= 0;
}
static int same(const struct si_bt_source *a, const struct si_bt_source *b) {
    return a && b && a->epoch && a->generation && a->epoch == b->epoch &&
           a->generation == b->generation && cp_process_identity_same(&a->process, &b->process);
}
/* Worker with mutex held. */
static int push(struct si_bt_bootstrap *s, enum si_bt_event_kind kind,
                const struct cp_bt_bootstrap *bootstrap) {
    unsigned limit = kind == SI_BT_LOST ? SI_BT_QUEUE_SLOTS : SI_BT_QUEUE_MESSAGES;
    if (s->count >= limit)
        return 0;
    struct si_bt_event *event = &s->events[(s->head + s->count) % SI_BT_QUEUE_SLOTS];
    memset(event, 0, sizeof(*event));
    event->kind = kind;
    event->source = s->source;
    if (bootstrap)
        event->bootstrap = *bootstrap;
    ++s->count;
    return 1;
}
static void lose(struct si_bt_bootstrap *s, struct cp_bt_channel *channel) {
    if (channel->fd < 0)
        return;
    close(channel->fd);
    channel->fd = -1;
    channel->state = CP_BT_CHANNEL_FAILED;
    pthread_mutex_lock(&s->mutex);
    s->valid = s->offered = s->accept = s->listener_pending = 0;
    int pushed = push(s, SI_BT_LOST, NULL);
    pthread_mutex_unlock(&s->mutex);
    if (!pushed)
        cp_log_puts("[si-bt] reserved loss slot invariant failed\n");
}
static void *produce(void *context) {
    struct si_bt_bootstrap *s = context;
    struct cp_bt_channel channel;
    memset(&channel, 0, sizeof(channel));
    channel.fd = -1;
    for (;;) {
        pthread_mutex_lock(&s->mutex);
        unsigned stopped = s->stopped, pending = s->count;
        unsigned accept_offer = s->valid && s->accept;
        s->accept = 0;
        pthread_mutex_unlock(&s->mutex);
        if (stopped)
            break;
        if (pending && !s->wake(s->context))
            lose(s, &channel);
        struct pollfd events[2] = {{channel.fd < 0 && !pending ? s->listener : -1, POLLIN, 0},
                                   {channel.fd, POLLIN, 0}};
        if (cp_bt_channel_wants_write(&channel))
            events[1].events |= POLLOUT;
        int result = poll(events, 2, SI_BT_POLL_MS);
        if (result < 0) {
            if (errno == EINTR)
                continue;
            cp_log_printf("[si-bt] poll failed errno=%d\n", errno);
            break;
        }
        if (events[0].revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
        if (events[0].revents & POLLIN) {
            int fd = accept(s->listener, NULL, NULL);
            if (fd >= 0) {
                if (!cp_bt_channel_init(&channel, fd, CP_BT_CHANNEL_SERVER, s->uid)) {
                    cp_log_printf("[si-bt] peer admission refused stage=%s errno=%d\n",
                                  channel.admission_stage ? channel.admission_stage : "unknown",
                                  errno);
                    close(fd);
                    channel.fd = -1;
                } else {
                    pthread_mutex_lock(&s->mutex);
                    if (s->counter == UINT64_MAX) {
                        pthread_mutex_unlock(&s->mutex);
                        close(fd);
                        channel.fd = -1;
                        break;
                    }
                    memset(&s->source, 0, sizeof(s->source));
                    s->source.epoch = ++s->counter;
                    s->source.process = channel.peer;
                    s->valid = s->offered = s->listener_pending = s->listener_ready = 0;
                    s->listener_version = 0;
                    memset(&s->listener_status, 0, sizeof(s->listener_status));
                    pthread_mutex_unlock(&s->mutex);
                }
            }
        }
        if (channel.fd >= 0) {
            uint64_t now = now_ms();
            enum cp_bt_channel_state state = cp_bt_channel_pump(&channel, now);
            if (state != CP_BT_CHANNEL_FAILED && accept_offer) {
                if (!cp_bt_channel_accept(&channel, now))
                    state = CP_BT_CHANNEL_FAILED;
                else {
                    pthread_mutex_lock(&s->mutex);
                    s->offered = s->accept = 0;
                    pthread_mutex_unlock(&s->mutex);
                    if (!s->wake(s->context))
                        lose(s, &channel);
                }
            }
            pthread_mutex_lock(&s->mutex);
            unsigned send_status = s->valid && !s->stopped && !s->offered && s->listener_pending;
            unsigned ready = s->listener_ready;
            uint64_t version = s->listener_version;
            struct cp_bt_listener listener = s->listener_status;
            pthread_mutex_unlock(&s->mutex);
            if (send_status && channel.state == CP_BT_CHANNEL_ACTIVE &&
                cp_bt_channel_listener(&channel, &listener, ready)) {
                pthread_mutex_lock(&s->mutex);
                if (s->listener_version == version)
                    s->listener_pending = 0;
                pthread_mutex_unlock(&s->mutex);
            }
            if (state == CP_BT_CHANNEL_FAILED || channel.state == CP_BT_CHANNEL_FAILED)
                lose(s, &channel);
            else if (channel.state == CP_BT_CHANNEL_OFFERED) {
                pthread_mutex_lock(&s->mutex);
                if (!s->valid || channel.generation != s->source.generation) {
                    s->source.generation = channel.generation;
                    s->listener_pending = s->listener_ready = 0;
                    s->listener_version = 0;
                    memset(&s->listener_status, 0, sizeof(s->listener_status));
                    s->valid = s->offered = 1;
                    int pushed = push(s, SI_BT_OFFER, &channel.bootstrap);
                    pthread_mutex_unlock(&s->mutex);
                    if (!pushed)
                        lose(s, &channel);
                } else
                    pthread_mutex_unlock(&s->mutex);
            }
        }
    }
    lose(s, &channel);
    s->wake(s->context);
    return NULL;
}
static void unlink_owned(struct si_bt_bootstrap *s) {
    struct stat node;
    if (!lstat(s->path, &node) && S_ISSOCK(node.st_mode) && node.st_uid == geteuid() &&
        node.st_dev == s->device && node.st_ino == s->inode)
        unlink(s->path);
}
struct si_bt_bootstrap *si_bt_bootstrap_start(const char *path, uid_t uid, int (*wake)(void *),
                                              void *context) {
    struct sockaddr_un address;
    struct stat node;
    if (!path || path[0] != '/' || strlen(path) >= sizeof(address.sun_path) || uid == (uid_t)-1 ||
        !wake)
        return NULL;
    struct si_bt_bootstrap *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->owner = pthread_self();
    s->listener = -1;
    s->wake = wake;
    s->context = context;
    s->uid = uid;
    strcpy(s->path, path);
    if (pthread_mutex_init(&s->mutex, NULL)) {
        free(s);
        return NULL;
    }
    if (pthread_cond_init(&s->condition, NULL)) {
        pthread_mutex_destroy(&s->mutex);
        free(s);
        return NULL;
    }
    s->listener = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path);
    if (s->listener < 0 || !flags(s->listener) ||
        bind(s->listener, (struct sockaddr *)&address, sizeof(address)))
        goto failed;
    if (lstat(path, &node) || !S_ISSOCK(node.st_mode) || node.st_uid != geteuid())
        goto failed;
    s->device = node.st_dev;
    s->inode = node.st_ino;
    if (chmod(path, 0600) || listen(s->listener, 1) ||
        pthread_create(&s->worker, NULL, produce, s)) {
        unlink_owned(s);
        goto failed;
    }
    return s;
failed:
    if (s->listener >= 0)
        close(s->listener);
    pthread_cond_destroy(&s->condition);
    pthread_mutex_destroy(&s->mutex);
    free(s);
    return NULL;
}
int si_bt_bootstrap_take(struct si_bt_bootstrap *s, struct si_bt_event *event) {
    if (!on_si(s) || !event)
        return 0;
    pthread_mutex_lock(&s->mutex);
    int found = s->count != 0;
    if (found) {
        *event = s->events[s->head];
        s->head = (s->head + 1) % SI_BT_QUEUE_SLOTS;
        --s->count;
    }
    pthread_mutex_unlock(&s->mutex);
    return found;
}
int si_bt_bootstrap_current(struct si_bt_bootstrap *s, const struct si_bt_source *source) {
    if (!on_si(s))
        return 0;
    pthread_mutex_lock(&s->mutex);
    int current = s->valid && !s->stopped && same(source, &s->source);
    pthread_mutex_unlock(&s->mutex);
    return current;
}
int si_bt_bootstrap_accepted(struct si_bt_bootstrap *s, const struct si_bt_source *source) {
    if (!on_si(s))
        return 0;
    pthread_mutex_lock(&s->mutex);
    int accepted = s->valid && !s->stopped && !s->offered && same(source, &s->source);
    pthread_mutex_unlock(&s->mutex);
    return accepted;
}
int si_bt_bootstrap_listener(struct si_bt_bootstrap *s, const struct si_bt_source *source,
                             const struct cp_bt_listener *listener, unsigned ready) {
    if (!on_si(s) || !cp_bt_listener_valid(listener, ready))
        return 0;
    pthread_mutex_lock(&s->mutex);
    int valid = s->valid && !s->stopped && !s->offered && same(source, &s->source);
    if (valid && !(s->listener_version && s->listener_ready == ready &&
                   cp_bt_listener_same(&s->listener_status, listener))) {
        valid = s->listener_version < UINT64_MAX &&
                cp_bt_listener_transition(&s->listener_status, s->listener_ready, listener, ready);
        if (valid) {
            ++s->listener_version;
            s->listener_status = *listener;
            s->listener_ready = ready;
            s->listener_pending = 1;
        }
    }
    pthread_mutex_unlock(&s->mutex);
    return valid;
}
int si_bt_bootstrap_accept(struct si_bt_bootstrap *s, const struct si_bt_source *source) {
    if (!on_si(s))
        return 0;
    pthread_mutex_lock(&s->mutex);
    int current = s->valid && !s->stopped && same(source, &s->source);
    if (current && s->offered)
        s->accept = 1;
    pthread_mutex_unlock(&s->mutex);
    return current;
}
int si_bt_bootstrap_stop(struct si_bt_bootstrap *s) {
    if (!s)
        return 0;
    pthread_mutex_lock(&s->mutex);
    while (s->joining)
        pthread_cond_wait(&s->condition, &s->mutex);
    s->stopped = 1;
    s->valid = 0;
    if (s->joined) {
        pthread_mutex_unlock(&s->mutex);
        return 1;
    }
    s->joining = 1;
    pthread_mutex_unlock(&s->mutex);
    int joined = !pthread_join(s->worker, NULL);
    if (joined) {
        close(s->listener);
        s->listener = -1;
        unlink_owned(s);
    }
    pthread_mutex_lock(&s->mutex);
    s->joined = joined;
    s->joining = 0;
    pthread_cond_broadcast(&s->condition);
    pthread_mutex_unlock(&s->mutex);
    return joined;
}
int si_bt_bootstrap_destroy(struct si_bt_bootstrap *s) {
    if (!on_si(s))
        return 0;
    pthread_mutex_lock(&s->mutex);
    int ok = s->joined && !s->count && !s->valid;
    pthread_mutex_unlock(&s->mutex);
    if (!ok)
        return 0;
    pthread_cond_destroy(&s->condition);
    pthread_mutex_destroy(&s->mutex);
    free(s);
    return 1;
}
