#include "../src/carplay_video_service/session_control.h"
#include <arpa/inet.h>
#include <assert.h>
#include <string.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>

static unsigned zoom_calls;
static int zoom(void *context, uint64_t epoch, int steps) {
    assert(context == &zoom_calls && epoch == 42);
    assert(steps == -2 || steps == 3);
    ++zoom_calls;
    return 1;
}
static void request(VSSessionControl *c, int fd, const char *text, char expected, double now) {
    assert(send(fd, text, strlen(text), 0) == (ssize_t)strlen(text));
    struct pollfd ready = {fd, POLLIN, 0};
    int received = 0;
    for (unsigned attempt = 0; attempt < 100 && !received; ++attempt) {
        vs_session_control_poll(c, now);
        received = poll(&ready, 1, 5);
    }
    assert(received == 1);
    char reply = 0;
    assert(recv(fd, &reply, 1, 0) == 1);
    assert(reply == expected);
    if (!strncmp(text, "CPMAP5 ", 7) || !strncmp(text, "CPMAP6 ", 7)) {
        unsigned char epoch[8];
        assert(recv(fd, epoch, sizeof(epoch), MSG_WAITALL) == sizeof(epoch));
        const unsigned char expected_epoch[8] = {0, 0, 0, 0, 0, 0, 0, 42};
        assert(!memcmp(epoch, expected_epoch, sizeof(epoch)));
    }
}
int main(void) {
    VSSessionControl c;
    assert(vs_session_control_open(&c) == 0);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(VS_SESSION_CONTROL_PORT);
    assert(connect(fd, (struct sockaddr *)&address, sizeof(address)) == 0);
    c.main_active = 1;
    request(&c, fd, "CPMAP3 100-1 0 0\n", 'A', 1);
    request(&c, fd, "CPMAP4 100-1 0 0\n", 'O', 2);
    assert(c.connected == 0); /* main ownership never invents wired intent */
    c.splash_active = 1;
    request(&c, fd, "CPMAP4 100-1 0 0\n", 'N', 3);
    c.video_active = 1;
    request(&c, fd, "CPMAP4 100-1 0 2 1\n", 'M', 4);
    assert(c.view == 2 && c.menu == 0);
    request(&c, fd, "CPMAP3 100-1 1 1 1\n", 'V', 5);
    assert(c.connected == 1 && c.menu == 1);
    c.main_active = 0;
    request(&c, fd, "CPMAP4 100-1 0 0\n", 'V', 6);
    c.video_epoch = 42;
    c.zoom = zoom;
    c.zoom_context = &zoom_calls;
    request(&c, fd, "CPMAP5 100-1 0 0 0 0 0\n", 'V', 6.1);
    request(&c, fd, "CPMAP5 100-1 0 0 0 42 -2\n", 'V', 6.2);
    request(&c, fd, "CPMAP5 100-1 0 0 0 42 3\n", 'V', 6.3);
    assert(zoom_calls == 2);
    request(&c, fd, "CPMAP5 100-1 0 0 0 41 -2\n", 'V', 6.4);
    request(&c, fd, "CPMAP5 100-2 0 0 0 42 -2\n", 'V', 6.5);
    assert(zoom_calls == 2); /* stale stream and changed Java session */
    /* CPMAP6 carries the VC map selection; reply and zoom lease are unchanged. */
    assert(c.cluster_map == CV_MAP_CLUSTER_CARPLAY);
    request(&c, fd, "CPMAP6 100-1 0 0 0 0 0 0\n", 'V', 6.55);
    request(&c, fd, "CPMAP6 100-1 0 0 0 0 42 -2\n", 'V', 6.6);
    assert(c.cluster_map == CV_MAP_CLUSTER_STOCK && zoom_calls == 3);
    request(&c, fd, "CPMAP5 100-1 0 0 0 0 0\n", 'V', 6.7);
    assert(c.cluster_map == CV_MAP_CLUSTER_CARPLAY); /* legacy client: CarPlay map */
    request(&c, fd, "CPMAP6 100-1 0 0 0 1 0 0\n", 'V', 6.8);
    assert(c.cluster_map == CV_MAP_CLUSTER_CARPLAY);
    request(&c, fd, "CPMAP6 100-1 0 0 0 0 0 0\n", 'V', 6.9);
    assert(c.cluster_map == CV_MAP_CLUSTER_STOCK);
    c.video_active = 0;
    request(&c, fd, "CPMAP4 100-1 0 0\n", 'P', 7);
    c.splash_active = 0;
    request(&c, fd, "CPMAP4 100-1 0 0\n", 'A', 8);
    const char *bad = "CPMAP4 100-1 1 0 0 garbage\n";
    assert(send(fd, bad, strlen(bad), 0) == (ssize_t)strlen(bad));
    for (unsigned attempt = 0; attempt < 100 && c.client >= 0; ++attempt) {
        vs_session_control_poll(&c, 9);
        poll(NULL, 0, 5);
    }
    assert(c.client == -1 && c.connected == 0);
    assert(c.cluster_map == CV_MAP_CLUSTER_CARPLAY); /* legacy CPMAP4 selected CarPlay */
    close(fd);
    c.cluster_map = CV_MAP_CLUSTER_STOCK; /* rejected records and disconnects retain it */
    const char *invalid_zoom[] = {
        "CPMAP5 100-1 0 0 0 42 -33\n",        "CPMAP5 100-1 0 0 0 18446744073709551616 1\n",
        "CPMAP5 100-1 0 0 0 -1 1\n",          "CPMAP5 100-1 0 0 0 42\n",
        "CPMAP5 100-1 0 0 0 42 1 trailing\n", "CPMAP6 100-1 0 0 0 2 42 1\n",
        "CPMAP6 100-1 0 0 0 42 1\n",          "CPMAP6 100-1 0 0 0 1 42 1 trailing\n"};
    for (unsigned i = 0; i < sizeof(invalid_zoom) / sizeof(invalid_zoom[0]); ++i) {
        /* Isolate parser rejection from rapid TCP reconnect/RST behavior. */
        int pair[2];
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        c.client = pair[0];
        int flags = fcntl(c.client, F_GETFL, 0);
        assert(flags >= 0 && fcntl(c.client, F_SETFL, flags | O_NONBLOCK) >= 0);
        fd = pair[1];
        assert(send(fd, invalid_zoom[i], strlen(invalid_zoom[i]), 0) ==
               (ssize_t)strlen(invalid_zoom[i]));
        vs_session_control_poll(&c, 10 + i);
        assert(c.client == -1 && c.connected == 0 && zoom_calls == 3);
        assert(c.cluster_map == CV_MAP_CLUSTER_STOCK);
        close(fd);
    }
    vs_session_control_close(&c);
    return 0;
}
