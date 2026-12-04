#include "../common/async_log.h"
#include "receiver.h"
#include "media_log.h"
#include "../common/carplay_video_config.h"
#include "../common/carplay_video/receiver_ipc.h"
#include "../common/carplay_video/decoder_lifetime.h"
#include "screen_parser.h"
#include "screen_aead.h"
#if CARPLAY_VIDEO_MAIN
#include "main_video/supervisor.h"
#ifndef VS_MAIN_DECODER_PATH
#define VS_MAIN_DECODER_PATH "/mnt/app/root/hooks/wireless_video_decoder"
#endif
#define VS_MAIN_DURATION_SECONDS CP_DECODER_SERVICE_SECONDS
#define VS_MAIN_CONNECT_TIMEOUT_MS 10000u
#endif
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdio.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define VS_RX_TICK_MS 50
#define VS_RX_READ_BYTES 16384u
struct VSReceiver {
    const char *path;
    struct VSReceiver *splash_receiver;
    int splash_lane;
#if CARPLAY_VIDEO_MAIN
    struct VSReceiver *main_receiver;
    int main_lane;
    struct wvs_supervisor main_video;
#endif
    pthread_mutex_t lock;
    pthread_t thread;
    int ipc, wake[2], owner, listener, network, active, main_presenting;
    uint64_t generation;
    struct cv_request request;
    VSVideoPipeline video;
    VSScreenParser parser;
    VSScreenAEAD modern;
};
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (unsigned)t.tv_nsec / 1000000;
}
static void close_fd(int *fd) {
    if (*fd >= 0)
        close(*fd);
    *fd = -1;
}
static int configure_fd(int fd) {
    int f = fcntl(fd, F_GETFL, 0);
#ifdef SO_NOSIGPIPE
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)))
        return -1;
#endif
    return f < 0 || fcntl(fd, F_SETFL, f | O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0
               ? -1
               : 0;
}
static void send_media_command(void *arg, int view) {
    VSReceiver *r = arg;
    uint8_t event = view < 0    ? CV_EVENT_IDR
                    : view == 2 ? CV_EVENT_CLASSIC
                    : view      ? CV_EVENT_SMALL
                                : CV_EVENT_FULL;
    /* owner stays open until vs_apv_stream_close has joined this callback's thread. */
    if (send(r->owner, &event, 1, MSG_NOSIGNAL) != 1)
        shutdown(r->owner, SHUT_RDWR);
}
#if CARPLAY_VIDEO_MAIN
static void request_main_idr(void *arg) {
    send_media_command(arg, -1);
}
#endif
static int handle_screen_message(void *arg, const uint8_t *header, uint8_t *body, size_t n) {
    VSReceiver *r = arg;
    if (header[CV_FRAME_KIND_OFFSET] == CV_FRAME_CONFIG && n > CV_CONFIG_LIMIT)
        return -1;
    if (r->request.mode == CV_CHACHA && header[CV_FRAME_KIND_OFFSET] == CV_FRAME_VIDEO) {
        uint8_t *plain = malloc(n ? n : 1);
        size_t count = 0;
        if (!plain)
            return -1;
        int ok = vs_screen_aead_decrypt_frame(&r->modern, r->video.length_size, header, body, n,
                                              plain, n, &count);
        int result =
            ok ? vs_video_pipeline_authenticated_message(&r->video, header, plain, count) : -1;
        cv_wipe(plain, n);
        free(plain);
        return result;
    }
    return vs_video_pipeline_message(&r->video, header, body, n);
}
static void reset_stream(VSReceiver *r) {
    pthread_mutex_lock(&r->lock);
    r->main_presenting = 0;
    pthread_mutex_unlock(&r->lock);
#if CARPLAY_VIDEO_MAIN
    wvs_close(&r->main_video);
#endif
    pthread_mutex_lock(&r->lock);
    r->active = 0;
    close_fd(&r->listener);
    close_fd(&r->network);
    vs_screen_parser_finish(&r->parser);
    vs_video_pipeline_finish(&r->video);
    vs_screen_aead_clear(&r->modern);
    cv_wipe(&r->request, sizeof(r->request));
    pthread_mutex_unlock(&r->lock);
    close_fd(&r->owner);
}
static int open_network_listener(struct cv_request *q, uint16_t *port) {
    int fd = -1, one = 1;
    struct sockaddr_storage address;
    socklen_t length = cp_ip_sockaddr(&q->bind, q->port, &address);
    if (!length) {
        return -1;
    }
    fd = socket(address.ss_family, SOCK_STREAM, 0);
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one))) {
        goto fail;
    }
    if (address.ss_family == AF_INET6) {
        int only = cp_ip_valid(&q->peer, 0) ? 1 : 0;
        if (setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &only, sizeof(only))) {
            goto fail;
        }
    }
    if (bind(fd, (struct sockaddr *)&address, length)) {
        goto fail;
    }

    if (configure_fd(fd) || listen(fd, 1))
        goto fail;
    struct sockaddr_storage actual;
    socklen_t size = sizeof(actual);
    if (getsockname(fd, (struct sockaddr *)&actual, &size))
        goto fail;
    *port = ntohs(actual.ss_family == AF_INET6 ? ((struct sockaddr_in6 *)&actual)->sin6_port
                                               : ((struct sockaddr_in *)&actual)->sin_port);
    return fd;
fail:
    close_fd(&fd);
    return -1;
}
static int send_setup_reply(int fd, unsigned status, uint16_t port) {
    uint8_t bytes[CV_REPLY_BYTES] = {0};
    memcpy(bytes, CV_MAGIC, CV_MAGIC_BYTES);
    bytes[CV_STATUS_OFFSET] = (uint8_t)status;
    bytes[CV_REPLY_PORT_OFFSET] = (uint8_t)(port >> 8);
    bytes[CV_REPLY_PORT_OFFSET + 1] = (uint8_t)port;
    return send(fd, bytes, sizeof(bytes), MSG_NOSIGNAL) == sizeof(bytes) ? 0 : -1;
}
static int start_stream(VSReceiver *r, const uint8_t *wire) {
    uint16_t port = 0;
    cp_aes_ctr_api crypto;
    memset(&crypto, 0, sizeof(crypto));
    if (r->splash_lane) {
        if (memcmp(wire, CV_MAGIC, CV_MAGIC_BYTES) || wire[CV_MODE_OFFSET] != CV_SPLASH)
            return CV_INVALID;
        unsigned i;
        for (i = CV_RESERVED_OFFSET; i < CV_REQUEST_BYTES; ++i)
            if (wire[i])
                return CV_INVALID;
        r->active = 1;
        r->request.mode = CV_SPLASH;
        cp_log_printf("VS splash-owner active=1 source=bluetooth\n");
        return send_setup_reply(r->owner, CV_OK, 0) ? CV_UNAVAILABLE : CV_OK;
    }
    if (!cv_decode_request(&r->request, wire))
        return CV_INVALID;
#ifdef __QNX__
    unsigned expected_port = r->request.mode == CV_AES_CTR ? CV_USB_PORT : CV_WIRELESS_PORT;
#if CARPLAY_VIDEO_MAIN
    if (r->main_lane)
        expected_port = CV_WIRELESS_MAIN_PORT;
#endif
    if (r->request.port != expected_port)
        return CV_INVALID;
#endif
    if (r->request.mode == CV_CHACHA &&
        (!cp_ip_valid(&r->request.bind, 0) || !cp_ip_valid(&r->request.peer, 0))) {
        return CV_INVALID;
    }
#if CARPLAY_VIDEO_MAIN
    if (r->main_lane) {
        if (!cp_ip_valid(&r->request.bind, 0) || !cp_ip_valid(&r->request.peer, 0)) {
            return CV_INVALID;
        }
        if (access(VS_MAIN_DECODER_PATH, X_OK)) {
            return CV_UNAVAILABLE;
        }
        r->listener = open_network_listener(&r->request, &port);
        if (r->listener < 0 || send_setup_reply(r->owner, CV_OK, port))
            return CV_UNAVAILABLE;
        cp_log_printf("VS receive-ready type=110 port=%u\n", port);
        return CV_OK;
    }
#endif
    if (r->request.mode == CV_AES_CTR) {
        if (cp_aes_ctr_load(&crypto)) {
            return CV_UNAVAILABLE;
        }
        memcpy(crypto.key, r->request.key, CV_AES_BYTES);
        memcpy(crypto.iv, r->request.iv, CV_AES_BYTES);
    } else if (!vs_screen_aead_init(&r->modern, r->request.key, r->request.connection_id))
        return CV_UNAVAILABLE;
    int error = vs_video_pipeline_init(&r->video, r->request.mode == CV_AES_CTR ? &crypto : NULL);
    cv_wipe(&crypto, sizeof(crypto));
    cv_wipe(r->request.key, sizeof(r->request.key));
    cv_wipe(r->request.iv, sizeof(r->request.iv));
    if (error)
        return CV_UNAVAILABLE;
    r->video.live = vs_apv_stream_open(send_media_command, r);
    if (!r->video.live)
        return CV_UNAVAILABLE;
    r->parser.message = handle_screen_message;
    r->parser.context = r;
    r->listener = open_network_listener(&r->request, &port);
    if (r->listener < 0)
        return CV_UNAVAILABLE;
    if (send_setup_reply(r->owner, CV_OK, port))
        return CV_UNAVAILABLE;
    ++r->generation;
    if (!r->generation)
        ++r->generation;
    cp_log_printf("VS receive-ready type=111 port=%u mode=%u\n", port, r->request.mode);
    return CV_OK;
}
static void *receive_loop(void *arg) {
    VSReceiver *r = arg;
    uint8_t wire[CV_REQUEST_BYTES], bytes[VS_RX_READ_BYTES];
    size_t used = 0;
    uint64_t until = 0;
    int established = 0;
    for (;;) {
        struct pollfd f[4] = {{r->wake[0], POLLIN, 0},
                              {r->ipc, POLLIN, 0},
                              {r->owner, POLLIN, 0},
                              {r->network >= 0 ? r->network : r->listener, POLLIN, 0}};
        int tick_ms = VS_RX_TICK_MS;
#if CARPLAY_VIDEO_MAIN
        if (r->main_video.active) {
            tick_ms = WVS_TICK_MS;
        }
#endif
        int rc = poll(f, 4, tick_ms);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc < 0 || f[0].revents)
            break;
        if (f[1].revents & POLLIN) {
            int fd = accept(r->ipc, NULL, NULL);
            if (fd >= 0) {
                if (configure_fd(fd))
                    close(fd);
                else if (r->owner >= 0) {
                    send_setup_reply(fd, CV_BUSY, 0);
                    close(fd);
                } else {
                    r->owner = fd;
                    used = 0;
                    established = 0;
                    until = now_ms() + CV_IPC_TIMEOUT_MS;
                }
            }
        }
        if (r->owner < 0)
            continue;
        int end = 0, failed = 0;
        if (f[2].fd == r->owner && f[2].revents) {
            ssize_t n = recv(r->owner, established ? bytes : wire + used,
                             established ? sizeof(bytes) : sizeof(wire) - used, 0);
            if (n == 0)
                end = 1;
            else if (n < 0) {
                if (errno != EAGAIN && errno != EINTR)
                    end = 1;
            } else if (established) {
                end = failed = 1;
            } /* Owner sends no media bytes. */
            else {
                used += (size_t)n;
                if (used == sizeof(wire)) {
                    pthread_mutex_lock(&r->lock);
                    if (!memcmp(wire, CV_MAGIC, CV_MAGIC_BYTES) &&
                        wire[CV_MODE_OFFSET] == CV_PROBE && !wire[CV_RESERVED_OFFSET]) {
                        send_setup_reply(r->owner, CV_OK, 0);
                        close_fd(&r->owner);
                        used = 0;
                        until = 0;
                        cv_wipe(wire, sizeof(wire));
                        pthread_mutex_unlock(&r->lock);
                        continue;
                    }
                    int status = start_stream(r, wire);
                    pthread_mutex_unlock(&r->lock);
                    cv_wipe(wire, sizeof(wire));
                    if (status != CV_OK) {
                        send_setup_reply(r->owner, (unsigned)status, 0);
                        end = failed = 1;
                    } else {
                        established = 1;
                        until = now_ms() + CV_CONNECT_TIMEOUT_MS;
                        if (r->splash_lane)
                            until = 0;
#if CARPLAY_VIDEO_MAIN
                        if (r->main_lane)
                            until = now_ms() + VS_MAIN_CONNECT_TIMEOUT_MS;
#endif
                    }
                }
            }
        }
        if (!end && established && f[3].fd >= 0 && f[3].revents) {
            if (r->network < 0) {
                struct sockaddr_storage peer;
                socklen_t size = sizeof(peer);
                int fd = accept(r->listener, (struct sockaddr *)&peer, &size);
                if (fd >= 0) {
                    if (configure_fd(fd) || (cp_ip_valid(&r->request.peer, 0) &&
                                             !cp_ip_matches(&r->request.peer, &peer))) {
                        close(fd);
                    } else {
                        pthread_mutex_lock(&r->lock);
#if CARPLAY_VIDEO_MAIN
                        if (r->main_lane) {
                            wvs_start_crypto(&r->main_video, fd, VS_MAIN_DECODER_PATH,
                                             STDERR_FILENO, VS_MAIN_DURATION_SECONDS, &r->request,
                                             WSL_LIMIT, now_ms(), request_main_idr, r);
                            cv_wipe(r->request.key, sizeof(r->request.key));
                            r->main_presenting = r->main_video.error == WVS_OK;
                            close_fd(&r->listener);
                            pthread_mutex_unlock(&r->lock);
                            until = 0;
                            cp_log_puts("video_connected=1 mode=mmi_display type=110");
                            continue;
                        }
#endif
                        r->network = fd;
                        r->active = 1;
                        close_fd(&r->listener);
                        pthread_mutex_unlock(&r->lock);
                        until = 0;
                    }
                }
            } else {
                ssize_t n = recv(r->network, bytes, sizeof(bytes), 0);
                if (n == 0) {
                    end = 1;
                    failed = r->parser.used != 0;
                } else if (n < 0) {
                    if (errno != EAGAIN && errno != EINTR)
                        end = failed = 1;
                } else {
                    pthread_mutex_lock(&r->lock);
                    uint64_t before = r->parser.messages;
                    failed =
                        vs_screen_parser_feed(&r->parser, bytes, (size_t)n) != 0 || !r->video.live;
                    if (r->parser.messages && (!before || before / 120 != r->parser.messages / 120))
                        LOG_WARN("APALT", "received port=%u messages=%llu", r->request.port,
                                 (unsigned long long)r->parser.messages);
                    pthread_mutex_unlock(&r->lock);
                    if (failed)
                        end = 1;
                }
            }
        }
#if CARPLAY_VIDEO_MAIN
        if (r->main_video.active) {
            uint64_t tick_at = now_ms();
            enum wvs_state state = wvs_tick(&r->main_video, tick_at);
            if (state == WVS_DONE || state == WVS_FAILED) {
                end = 1;
                failed = state == WVS_FAILED;
            }
        }
#endif
        if (until && now_ms() >= until)
            end = failed = 1;
        if (end) {
            uint8_t event = failed ? CV_EVENT_FAILED : CV_EVENT_ENDED;
            send(r->owner, &event, 1, MSG_NOSIGNAL);
            reset_stream(r);
            cv_wipe(wire, sizeof(wire));
            used = 0;
        }
    }
    reset_stream(r);
    cv_wipe(wire, sizeof(wire));
    cv_wipe(bytes, sizeof(bytes));
    return NULL;
}
enum receiver_lane { VS_CLUSTER_LANE, VS_MAIN_LANE, VS_SPLASH_LANE };
static VSReceiver *receiver_open(const char *path, enum receiver_lane lane) {
    VSReceiver *r = calloc(1, sizeof(*r));
    struct sockaddr_un a;
    struct stat st;
    if (!r)
        return NULL;
    r->path = path;
    r->splash_lane = lane == VS_SPLASH_LANE;
#if CARPLAY_VIDEO_MAIN
    r->main_lane = lane == VS_MAIN_LANE;
#endif
    r->ipc = r->owner = r->listener = r->network = r->wake[0] = r->wake[1] = -1;
    if (pthread_mutex_init(&r->lock, NULL)) {
        free(r);
        return NULL;
    }
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(a.sun_path))
        goto fail;
    strcpy(a.sun_path, path);
    /* Caller holds the process singleton. Never remove a non-socket or a foreign file. */
    if (!lstat(a.sun_path, &st)) {
        if (!S_ISSOCK(st.st_mode) || st.st_uid != geteuid() || unlink(a.sun_path))
            goto fail;
    } else if (errno != ENOENT)
        goto fail;
    r->ipc = socket(AF_UNIX, SOCK_STREAM, 0);
    if (r->ipc < 0 || configure_fd(r->ipc))
        goto fail;
    mode_t mask = umask(077);
    int bound = bind(r->ipc, (struct sockaddr *)&a, sizeof(a));
    int bind_error = errno;
    umask(mask);
    if (bound) {
        errno = bind_error;
        goto fail;
    }
    if (chmod(a.sun_path, 0600) || listen(r->ipc, 2) ||
        socketpair(AF_UNIX, SOCK_STREAM, 0, r->wake))
        goto bound_fail;
    if (configure_fd(r->wake[0]) || configure_fd(r->wake[1]))
        goto bound_fail;
    if (pthread_create(&r->thread, NULL, receive_loop, r))
        goto bound_fail;
    return r;
bound_fail:
    unlink(a.sun_path);
fail:
    close_fd(&r->ipc);
    close_fd(&r->wake[0]);
    close_fd(&r->wake[1]);
    pthread_mutex_destroy(&r->lock);
    free(r);
    return NULL;
}
VSReceiver *vs_receiver_open(void) {
    VSReceiver *r = receiver_open(CV_CONTROL_PATH, VS_CLUSTER_LANE);
    if (r) {
        r->splash_receiver = receiver_open(CV_SPLASH_CONTROL_PATH, VS_SPLASH_LANE);
        if (!r->splash_receiver) {
            vs_receiver_close(r);
            return NULL;
        }
    }
#if CARPLAY_VIDEO_MAIN
    cp_log_printf("carplay-wireless-main-receiver=1\n");
    cp_log_printf("carplay-wireless-main-presentation=id59-v1\n");
#endif
#if CARPLAY_VIDEO_MAIN
    if (r) {
        r->main_receiver = receiver_open(CV_MAIN_CONTROL_PATH, VS_MAIN_LANE);
        if (!r->main_receiver) {
            vs_receiver_close(r);
            return NULL;
        }
    }
#endif
    return r;
}
int vs_receiver_zoom(void *context, uint64_t epoch, int steps) {
    VSReceiver *r = context;
    if (!steps || steps < -CV_MAP_ZOOM_MAX_STEPS || steps > CV_MAP_ZOOM_MAX_STEPS) {
        return 0;
    }
    unsigned char events[CV_MAP_ZOOM_MAX_STEPS];
    size_t count = (size_t)(steps < 0 ? -steps : steps);
    memset(events, steps < 0 ? CV_EVENT_ZOOM_IN : CV_EVENT_ZOOM_OUT, count);
    pthread_mutex_lock(&r->lock);
    int ready = epoch && r->active && r->generation == epoch && r->video.valid &&
                r->video.codec == CV_CODEC_AVC && r->video.live && r->owner >= 0;
    int sent = ready && send(r->owner, events, count, MSG_NOSIGNAL) == (ssize_t)count;
    if (ready && !sent) {
        shutdown(r->owner, SHUT_RDWR);
    }
    pthread_mutex_unlock(&r->lock);
    cp_log_printf("cluster_zoom epoch=%llu steps=%d sent=%d\n", (unsigned long long)epoch, steps,
                  sent);
    return sent;
}
uint64_t vs_receiver_active_epoch(VSReceiver *r) {
    pthread_mutex_lock(&r->lock);
    uint64_t epoch = r->active ? r->generation : 0;
    pthread_mutex_unlock(&r->lock);
    return epoch;
}
uint64_t vs_receiver_video_epoch(VSReceiver *r) {
    pthread_mutex_lock(&r->lock);
    uint64_t epoch = r->active && r->video.valid && r->video.codec == CV_CODEC_AVC && r->video.live
                         ? r->generation
                         : 0;
    pthread_mutex_unlock(&r->lock);
    return epoch;
}
/* Explicit scoped endpoints distinguish the parent-owned wired receiver from
 * the legacy stock hook's wildcard AES request. No Java intent is needed for
 * a valid native owner; the wildcard hook still uses its existing Java gate. */
static int native_cluster_owner(const VSReceiver *r) {
    return r->request.mode == CV_CHACHA ||
           (r->request.mode == CV_AES_CTR && cp_ip_valid(&r->request.bind, 0) &&
            cp_ip_valid(&r->request.peer, 0));
}
uint64_t vs_receiver_presentation_epoch(VSReceiver *r) {
    pthread_mutex_lock(&r->lock);
    uint64_t epoch = r->active && native_cluster_owner(r) && r->video.valid &&
                             r->video.codec == CV_CODEC_AVC && r->video.live
                         ? r->generation
                         : 0;
    pthread_mutex_unlock(&r->lock);
    return epoch;
}
int vs_receiver_main_presenting(VSReceiver *r) {
    int active = 0;
#if CARPLAY_VIDEO_MAIN
    if (r->main_receiver) {
        pthread_mutex_lock(&r->main_receiver->lock);
        active = r->main_receiver->main_presenting;
        pthread_mutex_unlock(&r->main_receiver->lock);
    }
#else
    (void)r;
#endif
    return active;
}
int vs_receiver_attach_decoder(VSReceiver *r, uint64_t epoch) {
    int pair[2], fd = -1;
    pthread_mutex_lock(&r->lock);
    if (r->active && r->generation == epoch && r->video.live &&
        !socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) {
        if (fcntl(pair[1], F_SETFD, FD_CLOEXEC) < 0) {
            close(pair[0]);
            close(pair[1]);
        } else if (vs_apv_stream_attach_decoder(r->video.live, pair[0])) {
            close(pair[1]);
        } else
            fd = pair[1];
    }
    pthread_mutex_unlock(&r->lock);
    return fd;
}
int vs_receiver_splash_active(VSReceiver *r) {
    int active = 0;
    if (r->splash_receiver) {
        pthread_mutex_lock(&r->splash_receiver->lock);
        active = r->splash_receiver->active;
        pthread_mutex_unlock(&r->splash_receiver->lock);
    }
    pthread_mutex_lock(&r->lock);
    active =
        active || (native_cluster_owner(r) && r->video.live && (r->listener >= 0 || r->active));
    pthread_mutex_unlock(&r->lock);
    return active;
}
void vs_receiver_close(VSReceiver *r) {
    if (!r)
        return;
    vs_receiver_close(r->splash_receiver);
#if CARPLAY_VIDEO_MAIN
    vs_receiver_close(r->main_receiver);
#endif
    shutdown(r->wake[1], SHUT_RDWR);
    pthread_join(r->thread, NULL);
    close_fd(&r->ipc);
    close_fd(&r->wake[0]);
    close_fd(&r->wake[1]);
    unlink(r->path);
    pthread_mutex_destroy(&r->lock);
    free(r);
}
