#include "cluster_bus.h"
#include "../../common/async_log.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define CLUSTER_BUS_LOG_LIMIT 8u

static void put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}
static uint32_t get32(const unsigned char *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void disconnect(struct cluster_bus *b, const char *why, uint64_t now) {
    if (b->fd >= 0) {
        close(b->fd);
        if (b->connected && ++b->drops <= CLUSTER_BUS_LOG_LIMIT) {
            cp_log_printf("cluster_bus stage=disconnected reason=%s errno=%d drops=%u\n", why,
                          errno, b->drops);
        }
    }
    b->fd = -1;
    b->connected = 0;
    b->queued = b->sent = b->header_used = 0;
    b->skip = 0;
    b->command_type = b->command_used = b->phone_command_count = 0;
    b->retry_at = now + CLUSTER_BUS_RETRY_MS;
}

/* Whole frame or nothing; overflow drops the link so reconnect replays sticky. */
static int enqueue(struct cluster_bus *b, unsigned type, unsigned flags, const void *p, size_t n) {
    if (!b->connected) {
        return 0;
    }
    if (b->sent) {
        memmove(b->queue, b->queue + b->sent, b->queued - b->sent);
        b->queued -= b->sent;
        b->sent = 0;
    }
    if (n > CPHB_MAX_PAYLOAD_BYTES || CPHB_HEADER_BYTES + n > CLUSTER_BUS_QUEUE_BYTES - b->queued) {
        disconnect(b, "queue_full", 0);
        return 0;
    }
    unsigned char *h = b->queue + b->queued;
    put32(h + CPHB_MAGIC_OFFSET, CPHB_MAGIC);
    put32(h + CPHB_SEQUENCE_OFFSET, b->sequence++);
    h[CPHB_TYPE_OFFSET] = (unsigned char)(type >> 8);
    h[CPHB_TYPE_OFFSET + 1] = (unsigned char)type;
    h[CPHB_FLAGS_OFFSET] = (unsigned char)flags;
    h[CPHB_RESERVED_OFFSET] = 0;
    put32(h + CPHB_LENGTH_OFFSET, (uint32_t)n);
    if (n) {
        memcpy(h + CPHB_HEADER_BYTES, p, n);
    }
    b->queued += CPHB_HEADER_BYTES + n;
    return 1;
}

/* Replay order matters: the RGI text precedes its guidance scene, so a
 * route-generation reset in Java never discards the scene that follows it. */
static const unsigned snapshot_types[CLUSTER_BUS_SNAPSHOT_COUNT] = {
    CPHB_EVT_RGD_UPDATE, CPHB_EVT_TEL_LISTS, CPHB_EVT_TEL_COMM, CPHB_EVT_GUIDANCE_SCENE};
static const unsigned snapshot_flags[CLUSTER_BUS_SNAPSHOT_COUNT] = {0, 0, 0, CPHB_FLAG_BINARY};

static void replay(struct cluster_bus *b, int framed) {
    if (framed) {
        (void)enqueue(b, CPHB_EVT_SYNC_BEGIN, 0, NULL, 0);
    }
    for (unsigned i = 0; i < CLUSTER_BUS_SNAPSHOT_COUNT; ++i) {
        if (b->sticky_n[i]) {
            (void)enqueue(b, snapshot_types[i],
                          CPHB_FLAG_STICKY | CPHB_FLAG_REPLAY | snapshot_flags[i], b->sticky[i],
                          b->sticky_n[i]);
        }
    }
    if (framed) {
        (void)enqueue(b, CPHB_EVT_SYNC_END, 0, NULL, 0);
    }
}

int cluster_bus_init(struct cluster_bus *b) {
    memset(b, 0, sizeof(*b));
    b->fd = -1;
    b->port = CPHB_PORT;
    b->queue = malloc(CLUSTER_BUS_QUEUE_BYTES);
    if (!b->queue) {
        cluster_bus_close(b);
        return 0;
    }
    return 1;
}

void cluster_bus_close(struct cluster_bus *b) {
    if (b->fd >= 0) {
        close(b->fd);
    }
    free(b->queue);
    for (unsigned i = 0; i < CLUSTER_BUS_SNAPSHOT_COUNT; ++i) {
        free(b->sticky[i]);
    }
    memset(b, 0, sizeof(*b));
    b->fd = -1;
}

int cluster_bus_publish(struct cluster_bus *b, unsigned type, const void *payload, size_t n) {
    unsigned index = 0;
    while (index < CLUSTER_BUS_SNAPSHOT_COUNT && snapshot_types[index] != type) {
        ++index;
    }
    if (index == CLUSTER_BUS_SNAPSHOT_COUNT || n > CPHB_MAX_PAYLOAD_BYTES) {
        return 0;
    }
    unsigned char *copy = realloc(b->sticky[index], n ? n : 1);
    if (!copy) {
        return 0;
    }
    memcpy(copy, payload, n);
    b->sticky[index] = copy;
    b->sticky_n[index] = n;
    (void)enqueue(b, type, CPHB_FLAG_STICKY | snapshot_flags[index], payload, n);
    return 1;
}
int cluster_bus_signal(struct cluster_bus *b, unsigned type, const void *payload, size_t n) {
    if (!((type == CPHB_EVT_GUIDANCE_ALIVE && n == CPHB_GUIDANCE_ALIVE_BYTES) ||
          (type == CPHB_EVT_PLAYBACK && n >= CPP_REQUEST_BYTES &&
           n <= CPP_REQUEST_BYTES + CPP_URL_LIMIT))) {
        return 0;
    }
    return enqueue(b, type, CPHB_FLAG_BINARY, payload, n);
}
void cluster_bus_session_reset(struct cluster_bus *b) {
    /* Retire the socket generation, including a partially read command/header. */
    disconnect(b, "session_reset", 0);
    b->retry_at = 0;
}
void cluster_bus_phone_clear_commands(struct cluster_bus *b) {
    b->phone_command_count = 0;
}
int cluster_bus_phone_command(struct cluster_bus *b, uint64_t now, unsigned char *out) {
    while (b->phone_command_count) {
        uint64_t queued = b->phone_command_at[0];
        memcpy(out, b->phone_commands[0], CPHB_PHONE_COMMAND_BYTES);
        --b->phone_command_count;
        memmove(b->phone_commands, b->phone_commands + 1,
                b->phone_command_count * sizeof(b->phone_commands[0]));
        memmove(b->phone_command_at, b->phone_command_at + 1,
                b->phone_command_count * sizeof(b->phone_command_at[0]));
        if (now >= queued && now - queued <= CPHB_PHONE_COMMAND_LIFETIME_MS) {
            return 1;
        }
    }
    return 0;
}
static void start_connect(struct cluster_bus *b, uint64_t now) {
    struct sockaddr_in address;
    int flags;
    b->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (b->fd < 0) {
        b->retry_at = now + CLUSTER_BUS_RETRY_MS;
        return;
    }
    /* QNX 6.5 setters may return positive on success; only < 0 is failure. */
    flags = fcntl(b->fd, F_GETFL, 0);
    if (flags < 0 || fcntl(b->fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(b->fd, F_SETFD, FD_CLOEXEC) < 0) {
        disconnect(b, "fcntl", now);
        return;
    }
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)b->port);
    address.sin_addr.s_addr = inet_addr(CPHB_HOST_ADDRESS);
    if (connect(b->fd, (struct sockaddr *)&address, sizeof(address)) < 0 && errno != EINPROGRESS) {
        disconnect(b, "connect", now);
    }
}

static void finish_connect(struct cluster_bus *b, uint64_t now) {
    struct pollfd p = {b->fd, POLLOUT, 0};
    int error = 0;
    socklen_t size = sizeof(error);
    if (poll(&p, 1, 0) <= 0) {
        return;
    }
    if (getsockopt(b->fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0 || error) {
        errno = error;
        disconnect(b, "connect_result", now);
        return;
    }
    b->connected = 1;
    if (++b->connects <= CLUSTER_BUS_LOG_LIMIT) {
        size_t sticky = 0;
        for (unsigned i = 0; i < CLUSTER_BUS_SNAPSHOT_COUNT; ++i) {
            sticky += b->sticky_n[i];
        }
        cp_log_printf("cluster_bus stage=connected port=%u connects=%u sticky_bytes=%u\n", b->port,
                      b->connects, (unsigned)sticky);
    }
    replay(b, 0);
}

/* Unknown command bodies are skipped. TEL is a bounded binary body; SYNC replays snapshots. */
static void read_commands(struct cluster_bus *b, uint64_t now) {
    unsigned char buffer[512];
    for (;;) {
        ssize_t n = recv(b->fd, buffer, sizeof(buffer), 0);
        if (n == 0) {
            disconnect(b, "peer_closed", now);
            return;
        }
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                disconnect(b, "recv", now);
            }
            return;
        }
        for (size_t at = 0; at < (size_t)n;) {
            if (b->skip) {
                size_t take = (size_t)n - at < b->skip ? (size_t)n - at : b->skip;
                if (b->command_type == CPHB_CMD_TEL || b->command_type == CPHB_CMD_PLAYBACK_REPLY ||
                    b->command_type == CPHB_CMD_PLAYBACK_EVENT) {
                    memcpy(b->command + b->command_used, buffer + at, take);
                    b->command_used += (unsigned)take;
                }
                b->skip -= (uint32_t)take;
                if (!b->skip && b->command_type == CPHB_CMD_PLAYBACK_REPLY && b->playback_reply) {
                    b->playback_reply(b->playback_context, b->command);
                }
                if (!b->skip && b->command_type == CPHB_CMD_PLAYBACK_EVENT && b->playback_event) {
                    b->playback_event(b->playback_context, b->command);
                }
                if (!b->skip && b->command_type == CPHB_CMD_TEL &&
                    b->phone_command_count < CPHB_PHONE_QUEUE_LIMIT) {
                    unsigned slot = b->phone_command_count++;
                    memcpy(b->phone_commands[slot], b->command, CPHB_PHONE_COMMAND_BYTES);
                    b->phone_command_at[slot] = now;
                }
                at += take;
                continue;
            }
            b->header[b->header_used++] = buffer[at++];
            if (b->header_used < CPHB_HEADER_BYTES) {
                continue;
            }
            b->header_used = 0;
            uint32_t length = get32(b->header + CPHB_LENGTH_OFFSET);
            unsigned type =
                (unsigned)b->header[CPHB_TYPE_OFFSET] << 8 | b->header[CPHB_TYPE_OFFSET + 1];
            if (get32(b->header + CPHB_MAGIC_OFFSET) != CPHB_MAGIC ||
                length > CPHB_MAX_PAYLOAD_BYTES) {
                disconnect(b, "bad_frame", now);
                return;
            }
            b->command_type =
                ((type == CPHB_CMD_TEL && length == CPHB_PHONE_COMMAND_BYTES) ||
                 ((type == CPHB_CMD_PLAYBACK_REPLY || type == CPHB_CMD_PLAYBACK_EVENT) &&
                  length == CPP_REPLY_BYTES)) &&
                        b->header[CPHB_FLAGS_OFFSET] == CPHB_FLAG_BINARY &&
                        !b->header[CPHB_RESERVED_OFFSET]
                    ? type
                    : 0;
            b->command_used = 0;
            b->skip = length;
            if (type == CPHB_CMD_SYNC_REQ) {
                replay(b, 1);
            }
        }
    }
}

void cluster_bus_flush(struct cluster_bus *b) {
    while (b->connected && b->sent < b->queued) {
        ssize_t n = send(b->fd, b->queue + b->sent, b->queued - b->sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                disconnect(b, "send", 0);
            }
            return;
        }
        b->sent += (size_t)n;
    }
    if (b->sent == b->queued) {
        b->sent = b->queued = 0;
    }
}

void cluster_bus_tick(struct cluster_bus *b, uint64_t now) {
    if (!b->queue) {
        return;
    }
    if (b->fd < 0) {
        if (now >= b->retry_at) {
            start_connect(b, now);
        }
        return;
    }
    if (!b->connected) {
        finish_connect(b, now);
        if (!b->connected) {
            return;
        }
    }
    read_commands(b, now);
    cluster_bus_flush(b);
}
