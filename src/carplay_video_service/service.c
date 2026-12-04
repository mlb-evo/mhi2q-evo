/* Connection controller and persistent initialization background. OMX stays in its child. */
#include "../common/async_log.h"
#include "../common/carplay_video/intent.h"
#include "session_control.h"
#include "readiness.h"
#include "receiver.h"
#include "../common/carplay_video/receiver_ipc.h"
#include "../common/carplay_video_config.h"
#include <sys/socket.h>
#include <spawn.h>
#include "renderer_child.h"
extern char **environ;
#ifdef __QNX__
#include "background.h"
#else
static int vs_background_open(void) {
    return 0;
}
static int vs_background_draw(int mode) {
    (void)mode;
    return 0;
}
static void vs_background_close(void) {}
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <time.h>
#include <errno.h>
#include <poll.h>
#ifdef __QNX__
#include <sys/dispatch.h>
#endif
#ifndef VS_SERVICE_LOCK
#define VS_SERVICE_LOCK "/tmp/carplay-video-service.lock"
#endif
#ifndef VS_DECODER_LOG
#define VS_DECODER_LOG "/tmp/carplay_video_probe.log"
#endif
#ifndef VS_SERVICE_PID
#define VS_SERVICE_PID "/tmp/carplay_video_service.pid"
#endif
#define VS_STARTUP_TIMEOUT_SECONDS 10
static volatile sig_atomic_t stopping;
static void stop(int sig) {
    (void)sig;
    stopping = 1;
}
static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
/* Match the runner's complete inventory contract; an unknown listing is closed. */
static int inventory_free(char *text) {
    unsigned expected = 0, count = 0;
    int header = 0, occupied = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        unsigned n;
        int end = 0;
        if (sscanf(line, "displaymanager knows %u displayables:%n", &n, &end) == 1 && end) {
            expected = n;
            ++header;
        }
        char *tail;
        errno = 0;
        long id = strtol(line, &tail, 10);
        if (tail != line && !errno && (*tail == ' ' || *tail == '\t' || !*tail)) {
            ++count;
            if (id == 3)
                occupied = 1;
        }
    }
    return header == 1 && count == expected && !occupied;
}
static int control_fd = -1;
static pid_t launch(const char *directory, const char *token, int check, int *reader,
                    int stream_fd) {
    int pipefd[2];
    if (check ? pipe(pipefd) : socketpair(AF_UNIX, SOCK_STREAM, 0, pipefd))
        return -1;
    if (!check) {
        int high = fcntl(pipefd[1], F_DUPFD, 5);
        if (high < 0) {
            close(pipefd[0]);
            close(pipefd[1]);
            return -1;
        }
        close(pipefd[1]);
        pipefd[1] = high;
    }
    int logfd = -1;
    char path[512], option[96];
    snprintf(path, sizeof(path), "%s/%s", directory,
             check ? "dmdt_capture" : "carplay_video_decoder");
    snprintf(option, sizeof(option), "--auto-session=%s", token);
    char *inventory_args[] = {path, "gd", NULL};
    char *decoder_args[] = {path,   "--live",     "--display",     "--no-overlay",
                            option, "--ipc-fd=3", "--stream-fd=4", NULL};
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    int error = posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    if (check) {
        error |= posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
        error |= posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDERR_FILENO);
        error |= posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    } else {
        logfd = open(VS_DECODER_LOG, O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (logfd < 0)
            error = 1;
        else {
            error |= posix_spawn_file_actions_adddup2(&actions, logfd, STDOUT_FILENO);
            error |= posix_spawn_file_actions_adddup2(&actions, logfd, STDERR_FILENO);
            if (logfd != 3)
                error |= posix_spawn_file_actions_addclose(&actions, logfd);
        }
        error |= posix_spawn_file_actions_adddup2(&actions, pipefd[1], 3);
        error |= posix_spawn_file_actions_adddup2(&actions, stream_fd, 4);
        if (stream_fd != 4)
            error |= posix_spawn_file_actions_addclose(&actions, stream_fd);
        if (pipefd[1] != 3)
            error |= posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    }
    pid_t pid = -1;
    if (!error)
        error =
            posix_spawn(&pid, path, &actions, NULL, check ? inventory_args : decoder_args, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipefd[1]);
    if (logfd >= 0)
        close(logfd);
    if (error) {
        close(pipefd[0]);
        return -1;
    }
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);
    fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
    if (check)
        *reader = pipefd[0];
    else
        control_fd = pipefd[0];
    return pid;
}
/* HU has no cksum utility. Supply POSIX CRC for installer copy verification. */
static uint32_t crc_byte(uint32_t crc, unsigned byte) {
    crc ^= (uint32_t)byte << 24;
    for (unsigned i = 0; i < 8; ++i)
        crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    return crc;
}
static int checksum_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 1;
    uint8_t data[8192];
    size_t n;
    uint64_t size = 0;
    uint32_t crc = 0;
    while ((n = fread(data, 1, sizeof(data), f)) > 0) {
        size += n;
        for (size_t i = 0; i < n; ++i)
            crc = crc_byte(crc, data[i]);
    }
    int bad = ferror(f);
    fclose(f);
    if (bad)
        return 1;
    for (uint64_t len = size; len; len >>= 8)
        crc = crc_byte(crc, (unsigned)(len & 255));
    printf("%u %llu\n", (unsigned)~crc, (unsigned long long)size);
    return 0;
}
int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--cksum"))
        return checksum_file(argv[2]);
    if (cp_log_start(STDERR_FILENO, "VS"))
        return 1;
    if (atexit(cp_log_stop)) {
        cp_log_stop();
        return 1;
    }
    if (argc >= 2 && !strcmp(argv[1], "--wait-ready")) {
        if ((argc != 3 && !(argc == 4 && !strcmp(argv[3], "--main"))) || argv[2][0] != '/' ||
            strlen(argv[2]) > 400)
            return 2;
        return vs_wait_ready(argv[2], argc == 4);
    }
    if (argc != 2 || argv[1][0] != '/' || strlen(argv[1]) > 400)
        return 2;
    char enabled[512];
    snprintf(enabled, sizeof(enabled), "%s/carplay_video_auto.enabled", argv[1]);
    cp_log_printf("VS startup: pid=%ld directory=%s\n", (long)getpid(), argv[1]);
    if (access(enabled, F_OK) != 0) {
        cp_log_printf("VS startup: skip enable-access path=%s errno=%d\n", enabled, errno);
        return 0;
    }
    if (access(VS_STOP_FILE, F_OK) == 0) {
        cp_log_printf("VS startup: skip stop-marker path=%s\n", VS_STOP_FILE);
        return 0;
    }
#ifdef __QNX__
    cp_log_printf("VS startup: stage=singleton name=carplay-video-service\n");
    name_attach_t *instance = name_attach(NULL, "carplay-video-service", 0);
    if (!instance) {
        perror("VS startup: singleton name_attach");
        return 1;
    }
#else
    int lock = open(VS_SERVICE_LOCK, O_CREAT | O_RDWR, 0600);
    struct flock exclusive;
    memset(&exclusive, 0, sizeof(exclusive));
    exclusive.l_type = F_WRLCK;
    if (lock < 0 || fcntl(lock, F_SETLK, &exclusive) < 0) {
        perror("VS startup: singleton lock");
        return 1;
    }
    fcntl(lock, F_SETFD, FD_CLOEXEC);
#endif
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    signal(SIGHUP, stop);
    signal(SIGPIPE, SIG_IGN);
    FILE *pidfile = fopen(VS_SERVICE_PID, "w");
    if (!pidfile) {
        perror("video service pidfile");
        return 1;
    }
    int pid_error = fprintf(pidfile, "%ld\n", (long)getpid()) < 0;
    if (fclose(pidfile))
        pid_error = 1;
    if (pid_error) {
        perror("video service pid write/close");
        return 1;
    }
    VSSessionControl connection;
    cp_log_printf("VS startup: stage=session-control\n");
    if (vs_session_control_open(&connection)) {
        perror("VS startup: session-control open");
        return 1;
    }
    if (!getenv("GRAPHICS_ROOT"))
        setenv("GRAPHICS_ROOT", "/proc/boot", 0);
    if (!getenv("IPL_CONFIG_DIR"))
        setenv("IPL_CONFIG_DIR", "/etc/eso/production", 0);
    /* Early boot may reach us before graphics is ready; let servicemgr apply its bounded restart
     * policy. */
    alarm(VS_STARTUP_TIMEOUT_SECONDS);
    cp_log_printf("VS startup: stage=background timeout-seconds=%d\n", VS_STARTUP_TIMEOUT_SECONDS);
    if (vs_background_open()) {
        cp_log_printf("VS startup: failed background errno=%d\n", errno);
        vs_session_control_close(&connection);
        return 1;
    }
    cp_log_printf("VS startup: stage=receiver\n");
    VSReceiver *receiver = vs_receiver_open();
    if (!receiver) {
        cp_log_printf("VS startup: failed receiver errno=%d\n", errno);
        vs_background_close();
        vs_session_control_close(&connection);
        return 1;
    }
    /* The maneuver plane (98) is independent of the phone/decoder lifecycle. */
    VSRendererChild renderer;
    vs_renderer_init(&renderer);
    uint64_t child_epoch = 0;
    VPIntent intent;
    memset(&intent, 0, sizeof(intent));
    double shell_at = 0, child_started = 0, pulse_at = 0;
    int shell_view = 0, sent_view = -1, sent_menu = -1, pulse_seen = 0;
    int cluster_map_logged = -1;
    pid_t child = 0;
    int checking = 0, reader = -1;
    char token[65] = {0}, inventory[8192];
    size_t used = 0;
    double retry = 0, deadline = 0, terminate_at = 0;
    unsigned failures = 0;
    cp_log_printf("VS ready: carplay-video-lifecycle=servicemgr-v1 " CV_BUILD_MARKER
                  " " CP_SS_MARKER " background=99 video=3\n");
    for (;;) {
        alarm(5); /* A blocked compositor call must not leave servicemgr with a live but stuck
                     PID. */
        double now = seconds();
        if (access(enabled, F_OK) != 0 || access(VS_STOP_FILE, F_OK) == 0)
            stopping = 1;
        int allowed = !stopping;
        uint64_t receive_epoch = vs_receiver_active_epoch(receiver);
        uint64_t presentation_epoch = vs_receiver_presentation_epoch(receiver);
        int splash = allowed && vs_receiver_splash_active(receiver);
        if (splash != connection.splash_active)
            cp_log_printf("VS splash-presentation active=%d\n", splash);
        connection.splash_active = splash;
        uint64_t video_epoch = vs_receiver_video_epoch(receiver);
        connection.video_active = allowed && video_epoch && video_epoch == receive_epoch;
        connection.main_active = allowed && vs_receiver_main_presenting(receiver);
        connection.video_epoch = video_epoch;
        connection.zoom = vs_receiver_zoom;
        connection.zoom_context = receiver;
        int java_connected = vs_session_control_poll(&connection, now);
        /* Native wired/wireless receivers own their session independently of stock SI/Java.
         * Only a connected cluster receiver can supply this fallback. Retain
         * Java view/menu updates and the same preflight/display lifecycle. */
        int native_video = presentation_epoch && presentation_epoch == receive_epoch;
        /* The VC map selection decides whether type111 is decoded at all; with the stock
         * map selected the stream is received but no decoder or display preflight runs. */
        int carplay_map = connection.cluster_map == CV_MAP_CLUSTER_CARPLAY;
        if (carplay_map != cluster_map_logged) {
            cp_log_printf("VS cluster-map selection=%s\n", carplay_map ? "carplay" : "stock");
            cluster_map_logged = carplay_map;
        }
        int wanted = allowed && receive_epoch && carplay_map && (java_connected || native_video);
        if (connection.view != shell_view || now - shell_at >= 0.5) {
            if (vs_background_draw(connection.view)) {
                stopping = 1;
                wanted = 0;
            }
            shell_view = connection.view;
            shell_at = now;
        }
        intent = connection.intent;
        if (native_video) {
            snprintf(intent.token, sizeof(intent.token), "0-%llu",
                     (unsigned long long)receive_epoch);
        }
        if (control_fd >= 0) {
            char bytes[64];
            ssize_t n = recv(control_fd, bytes, sizeof(bytes), 0);
            if (n > 0)
                for (ssize_t j = 0; j < n; ++j)
                    if (bytes[j] == 'P') {
                        pulse_at = now;
                        pulse_seen = 1;
                    }
            if (n == 0) {
                close(control_fd);
                control_fd = -1;
            }
            if (control_fd >= 0 && sent_view != connection.view) {
                char view = connection.view == 2 ? 'C' : connection.view ? 'S' : 'F';
                if (send(control_fd, &view, 1, 0) == 1) {
                    sent_view = connection.view;
                    struct timespec wall;
                    clock_gettime(CLOCK_REALTIME, &wall);
                    cp_log_printf("VS view-forward mode=%d mono=%.3f wall-ms=%lld\n", sent_view,
                                  seconds(),
                                  (long long)wall.tv_sec * 1000 + wall.tv_nsec / 1000000);
                }
            }
            if (control_fd >= 0 && sent_menu != connection.menu) {
                char menu = connection.menu ? 'H' : 'h';
                if (send(control_fd, &menu, 1, 0) == 1)
                    sent_menu = connection.menu;
            }
        }
        /* Inventory belongs to the receiver epoch, not the Java/native
         * presentation token. Native presentation becomes eligible after valid AVC input;
         * that handoff must not cancel an in-flight inventory check. A running
         * decoder still retains the token it was launched with. */
        int same =
            wanted && child_epoch == receive_epoch && (checking || !strcmp(token, intent.token));
        if (reader >= 0 && used < sizeof(inventory) - 1) {
            ssize_t n = read(reader, inventory + used, sizeof(inventory) - 1 - used);
            if (n > 0)
                used += (size_t)n;
        }
        if (child) {
            int status = 0;
            pid_t done = waitpid(child, &status, WNOHANG);
            if (done == child) {
                if (reader >= 0) {
                    ssize_t n;
                    while (used < sizeof(inventory) - 1 &&
                           (n = read(reader, inventory + used, sizeof(inventory) - 1 - used)) > 0)
                        used += (size_t)n;
                    close(reader);
                    reader = -1;
                }
                inventory[used] = 0;
                int passed = checking && !terminate_at && used < sizeof(inventory) - 1 &&
                             WIFEXITED(status) && !WEXITSTATUS(status) && inventory_free(inventory);
                cp_log_printf("VS child-exit pid=%ld preflight=%d status=%d pass=%d\n", (long)child,
                              checking, status, passed);
                child = 0;
                if (control_fd >= 0) {
                    close(control_fd);
                    control_fd = -1;
                }
                if (passed && same && !stopping) {
                    strcpy(token, intent.token);
                    int source = vs_receiver_attach_decoder(receiver, child_epoch);
                    int high = source >= 0 ? fcntl(source, F_DUPFD, 5) : -1;
                    if (source >= 0)
                        close(source);
                    if (high >= 0)
                        fcntl(high, F_SETFD, FD_CLOEXEC);
                    child = high >= 0 ? launch(argv[1], token, 0, &reader, high) : -1;
                    if (high >= 0)
                        close(high);
                    checking = 0;
                    terminate_at = 0;
                    deadline = 0;
                    if (child < 0)
                        child = 0;
                    if (child) {
                        child_started = pulse_at = now;
                        sent_view = -1;
                        sent_menu = -1;
                        pulse_seen = 0;
                    }
                    if (child)
                        cp_log_printf("VS decoder-start pid=%ld route=%s source=%s\n", (long)child,
                                      token, native_video ? "native" : "java");
                }
                if (!child) {
                    if (child_started && now - child_started > 30)
                        failures = 0;
                    double delay =
                        failures == 0 ? 0.25 : (double)(1u << (failures < 5 ? failures : 5));
                    if (delay > 15)
                        delay = 15;
                    retry = now + delay;
                    ++failures;
                    terminate_at = 0;
                }
            }
        }
        if (child && (stopping || !same || (checking && now >= deadline) ||
                      (!checking && now - pulse_at > (pulse_seen ? 2 : 25)))) {
            if (!terminate_at) {
                cp_log_printf("VS child-stop pid=%ld reason=%s wanted=%d receiver-epoch=%llu "
                              "child-epoch=%llu video-epoch=%llu presentation-epoch=%llu "
                              "java-connected=%d route=%s child-route=%s mono=%.3f\n",
                              (long)child,
                              stopping                       ? "shutdown"
                              : !carplay_map                 ? "stock-map-selected"
                              : !wanted                      ? "phone-disconnected"
                              : child_epoch != receive_epoch ? "receiver-epoch-changed"
                              : !same                        ? "session-token-changed"
                              : checking                     ? "preflight-timeout"
                                                             : "renderer-stalled",
                              wanted, (unsigned long long)receive_epoch,
                              (unsigned long long)child_epoch, (unsigned long long)video_epoch,
                              (unsigned long long)presentation_epoch, java_connected, intent.token,
                              token, now);
                kill(child, SIGTERM);
                terminate_at = now + 2;
            }
        }
        if (child && terminate_at && now >= terminate_at) {
            kill(child, SIGKILL);
            terminate_at = now + 2;
        }
        vs_renderer_tick(&renderer, argv[1], !stopping, now);
        if (stopping && !child && !vs_renderer_running(&renderer)) {
            break;
        }
        if (!child && wanted) {
            if (strcmp(token, intent.token) || child_epoch != receive_epoch) {
                child_epoch = receive_epoch;
                strcpy(token, intent.token);
                failures = 0;
                retry = 0;
            }
            if (now >= retry) {
                used = 0;
                checking = 1;
                terminate_at = 0;
                deadline = now + 5;
                child = launch(argv[1], token, 1, &reader, -1);
                if (child < 0) {
                    child = 0;
                    retry = now + 5;
                }
            }
        }
        /* Wake on Java state immediately; retain the bounded housekeeping tick.
         * A decoder pulse alone need not wake us (its timeout is two seconds). */
        struct pollfd wake = {connection.client >= 0 ? connection.client : connection.listener,
                              POLLIN, 0};
        poll(&wake, 1, 250);
    }
    vs_receiver_close(receiver);
    vs_background_close();
    vs_session_control_close(&connection);
    alarm(0);
#ifdef __QNX__
    name_detach(instance, 0);
#else
    close(lock);
#endif
    return 0;
}
