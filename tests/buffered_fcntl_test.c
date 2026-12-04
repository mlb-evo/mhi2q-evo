#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <unistd.h>
#include <time.h>
static int fail_command;
static int setter_contract(int fd, int command, ...) {
    va_list args;
    va_start(args, command);
    int value = va_arg(args, int);
    va_end(args);
    if (command == fail_command) {
        errno = EACCES;
        return -1;
    }
    int rc = fcntl(fd, command, value);
    return rc >= 0 && (command == F_SETFL || command == F_SETFD) ? 7 : rc;
}
#define fcntl setter_contract
#include "../src/carplay_audio_service/buffered_session.c"
#undef fcntl
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "BAP_FD_TEST"));
    struct buffered_session *s = calloc(1, sizeof(*s));
    assert(s);
    /* Both listener families: WLAN IPv4 and the wired USB IPv6 link. */
    for (unsigned family = 0; family < 2; ++family) {
        struct sockaddr_storage address = {0};
        socklen_t n = sizeof(address);
        struct cp_ip_address local;
        if (family) {
            struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)&address;
            v6->sin6_family = AF_INET6;
            v6->sin6_addr = in6addr_loopback;
        } else {
            struct sockaddr_in *v4 = (struct sockaddr_in *)&address;
            v4->sin_family = AF_INET;
            v4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        }
        int reservation = socket(address.ss_family, SOCK_STREAM, 0);
        assert(reservation >= 0 &&
               !bind(reservation, (struct sockaddr *)&address,
                     family ? sizeof(struct sockaddr_in6) : sizeof(struct sockaddr_in)));
        assert(!getsockname(reservation, (struct sockaddr *)&address, &n));
        close(reservation);
        unsigned port;
        if (family) {
            cp_ip_v6(&local, (struct sockaddr_in6 *)&address);
            port = ntohs(((struct sockaddr_in6 *)&address)->sin6_port);
        } else {
            cp_ip_v4(&local, ((struct sockaddr_in *)&address)->sin_addr.s_addr);
            port = ntohs(((struct sockaddr_in *)&address)->sin_port);
        }
        struct wai_buffered_configuration c = {.format = WAC_FORMAT_REFERENCE_AAC_LC_48000,
                                               .data_port = port,
                                               .stream_type = RX_STREAM_MAIN_BUFFERED_AUDIO};
        cp_ip_encode(c.bind, &local);
        cp_ip_encode(c.peer, &local);
        assert(buffered_session_open(s, &c));
        assert(fcntl(s->listener, F_GETFL, 0) & O_NONBLOCK);
        assert(fcntl(s->listener, F_GETFD, 0) & FD_CLOEXEC);
        int client = socket(address.ss_family, SOCK_STREAM, 0);
        assert(client >= 0 && !connect(client, (struct sockaddr *)&address, n));
        int accepted = 1;
        for (unsigned i = 0; s->fd < 0 && i < 100; ++i) {
            accepted = buffered_session_tick(s, 1000 + i);
            if (!accepted) {
                break;
            }
            struct timespec pause = {0, 1000000};
            nanosleep(&pause, NULL);
        }
        if (!accepted || s->fd < 0) {
            cp_log_printf("accept test family=%u rc=%d fd=%d errno=%d listener=%d\n", family,
                          accepted, s->fd, errno, s->listener);
            cp_log_stop();
        }
        assert(accepted && s->fd >= 0);
        assert(fcntl(s->fd, F_GETFL, 0) & O_NONBLOCK);
        assert(fcntl(s->fd, F_GETFD, 0) & FD_CLOEXEC);
        buffered_session_close(s);
        close(client);
        /* A configuration for another stream type is refused. */
        c.stream_type = RX_STREAM_MAIN_HIGH_AUDIO;
        assert(!buffered_session_open(s, &c) && errno == EINVAL);
        buffered_session_close(s);
        c.stream_type = RX_STREAM_MAIN_BUFFERED_AUDIO;
        const int commands[] = {F_GETFL, F_SETFL, F_SETFD};
        for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
            fail_command = commands[i];
            assert(!buffered_session_open(s, &c) && errno == EACCES);
            int listener = s->listener;
            buffered_session_close(s);
            assert(fcntl(listener, F_GETFD, 0) < 0 && errno == EBADF);
        }
        fail_command = 0;
    }
    free(s);
    cp_log_puts("Type103 fd contract: real positive setters on listener/accepted socket, injected "
                "failures and cleanup PASS");
    cp_log_stop();
    return 0;
}
