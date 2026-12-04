/* Host contract shim: real fd operations, successful positive setter results,
 * injected -1 failures, and cleanup that overwrites errno. Not a QNX driver. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
static int fail_command;
static int contract_fcntl(int fd, int command, ...) {
    va_list args;
    int value, result;
    va_start(args, command);
    value = va_arg(args, int);
    va_end(args);
    if (command == fail_command) {
        errno = EACCES;
        return -1;
    }
    result = fcntl(fd, command, value);
    if (result >= 0 && (command == F_SETFL || command == F_SETFD)) {
        errno = 0;
        return 7; /* Nonzero successful return permitted by the QNX contract. */
    }
    return result;
}
static int contract_close(int fd) {
    int result = close(fd);
    errno = 0; /* Successful cleanup must not erase the original failure. */
    return result;
}
#define fcntl contract_fcntl
#define close contract_close
#include "../src/carplay_audio_service/audio_session.c"
#include "../src/common/wireless_audio/audio_ipc.c"
#include "../src/carplay_audio_service/pcm_output.c"
#undef close
#undef fcntl
static int sink(void *ctx, const unsigned char *bytes, size_t n, const struct wac_packet *p) {
    (void)ctx;
    (void)bytes;
    (void)n;
    (void)p;
    return 1;
}
static int udp(void) {
    struct sockaddr_in address = {0};
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(fd >= 0);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(!bind(fd, (struct sockaddr *)&address, sizeof(address)));
    return fd;
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "FD_TEST"));
    struct was_session session;
    struct pcm_output output;
    struct wac_format pcm = {WAC_MEDIA_RATE, WAC_MEDIA_CHANNELS, WAC_PCM_BITS};
    struct in_addr peer;
    unsigned char shared[32] = {0};
    const int commands[] = {F_GETFL, F_SETFL, F_SETFD};
    const char *const operations[] = {"get_flags", "set_nonblock", "set_cloexec"};
    const char *const ipc_operations[] = {"ipc_get_flags", "ipc_nonblock", "ipc_cloexec"};
    const char *operation;
    int fd, pair[2];
    peer.s_addr = htonl(INADDR_LOOPBACK);
    fd = udp();
    assert(was_init(&session, fd, peer, shared, UINT64_MAX, WAC_FORMAT_REFERENCE_AAC_LC_48000, sink,
                    NULL, 1000));
    assert(session.nonblock_result == 7 && session.cloexec_result == 7);
    assert(fcntl(fd, F_GETFL, 0) & O_NONBLOCK);
    assert(fcntl(fd, F_GETFD, 0) & FD_CLOEXEC);
    was_close(&session);
    assert(!session.codec.active && session.fd == -1);
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        fail_command = commands[i];
        fd = udp();
        assert(!was_init(&session, fd, peer, shared, UINT64_MAX, WAC_FORMAT_REFERENCE_AAC_LC_48000,
                         sink, NULL, 1000));
        assert(errno == EACCES && session.error == WAS_SOCKET);
        assert(!strcmp(session.operation, operations[i]));
        assert(session.fd == -1 && !session.codec.active);
        assert(fcntl(fd, F_GETFD, 0) == -1 && errno == EBADF);
        assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
        assert(!wai_configure(pair[0], &operation));
        assert(errno == EACCES && !strcmp(operation, ipc_operations[i]));
        close(pair[0]);
        close(pair[1]);
    }
    fail_command = 0;
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    assert(wai_configure(pair[0], &operation) && !strcmp(operation, "ready"));
    assert(fcntl(pair[0], F_GETFL, 0) & O_NONBLOCK);
    assert(fcntl(pair[0], F_GETFD, 0) & FD_CLOEXEC);
    close(pair[0]);
    close(pair[1]);
    assert(pcm_output_open_pcm(&output, PCM_OUTPUT_MEDIA, &pcm, 0));
    pcm_output_close(&output);
    fail_command = F_SETFD;
    assert(!pcm_output_open_pcm(&output, PCM_OUTPUT_MEDIA, &pcm, 0));
    assert(output.error == EACCES && !strcmp(output.operation, "cloexec") && !output.pcm);
    cp_log_stop();
    return 0;
}
