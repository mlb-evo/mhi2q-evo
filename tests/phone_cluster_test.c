#include "../src/carplay_manager/telephony/phone_lists.h"
#include "../src/carplay_manager/cluster/cluster_bus.h"
#include <assert.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
/* Exercise the real descriptor operations, then QNX's positive setter success. */
static int positive_fcntl(int fd, int command, ...) {
    va_list args;
    va_start(args, command);
    int value = va_arg(args, int);
    va_end(args);
    int result = fcntl(fd, command, value);
    if (result >= 0 && (command == F_SETFL || command == F_SETFD)) {
        return 7;
    }
    return result;
}
#define fcntl positive_fcntl
#include "../src/carplay_manager/cluster/cluster_bus.c"
#undef fcntl
static void lists(void) {
    struct cm_phone_lists s = {0}, before;
    char text[CM_PHONE_LIST_TEXT_BYTES];
    unsigned char out[128];
    static const unsigned char start[] = {
        0x40, 0x40, 0, 0x5f, 0x41, 0x70, 0, 0x2c, 0, 1, 0, 4, 0, 0, 0,    4, 0, 1, 0, 4, 0, 2, 0, 4,
        0,    3,    0, 4,    0,    4,    0, 4,    0, 5, 0, 4, 0, 6, 0,    4, 0, 7, 0, 4, 0, 8, 0, 4,
        0,    9,    0, 6,    0,    3,    0, 20,   0, 5, 0, 4, 1, 0, 0x1c, 0, 6, 0, 4, 0, 0, 0, 4, 0,
        1,    0,    4, 0,    2,    0,    4, 0,    3, 0, 4, 0, 4, 0, 4,    0, 5, 0, 6, 0, 8, 0, 20};
    assert(cm_phone_lists_start(out, sizeof(out)) == sizeof(start));
    assert(!memcmp(out, start, sizeof(start)));
    assert(!cm_phone_lists_start(out, sizeof(start) - 1));
    /* Count followed by two separate indexed records. */
    static const unsigned char count[] = {0, 6, 0, 2, 0, 2};
    static const unsigned char first[] = {0, 26,  0, 1, 0, 6, 0, 0, 0, 0, 0, 6, 0,
                                          1, '1', 0, 0, 5, 0, 5, 1, 0, 5, 0, 6, 3};
    static const unsigned char second[] = {0, 26,  0, 1, 0, 6, 0, 0, 0, 1, 0, 6, 0,
                                           1, '2', 0, 0, 5, 0, 5, 1, 0, 5, 0, 6, 2};
    assert(cm_phone_lists_receive(&s, count, sizeof(count)));
    assert(cm_phone_lists_receive(&s, first, sizeof(first)));
    assert(cm_phone_lists_text(&s, text, sizeof(text)) && strstr(text, "r.n:n:0\n"));
    assert(cm_phone_lists_receive(&s, second, sizeof(second)));
    assert(cm_phone_lists_text(&s, text, sizeof(text)) && strstr(text, "r.n:n:2\n") &&
           strstr(text, "r.1.a:s:2\n"));
    before = s;
    unsigned char bad[sizeof(second)];
    memcpy(bad, second, sizeof(bad));
    bad[5] = 3;
    assert(!cm_phone_lists_receive(&s, bad, sizeof(bad)) && !memcmp(&s, &before, sizeof(s)));
    assert(!cm_phone_lists_receive(&s, second, sizeof(second) - 1) &&
           !memcmp(&s, &before, sizeof(s)));
    /* A new count cannot reuse rows from an older list. */
    static const unsigned char shrink[] = {0, 6, 0, 2, 0, 1};
    assert(cm_phone_lists_receive(&s, shrink, sizeof(shrink)));
    assert(cm_phone_lists_text(&s, text, sizeof(text)) && strstr(text, "r.n:n:0\n"));
    assert(cm_phone_lists_receive(&s, first, sizeof(first)));
    assert(cm_phone_lists_text(&s, text, sizeof(text)) && strstr(text, "r.n:n:1\n"));
    /* A decimal FaceTime ID is omitted from cellular dial lists. */
    unsigned char facetime[sizeof(first)];
    memcpy(facetime, first, sizeof(facetime));
    facetime[20] = 2;
    assert(cm_phone_lists_receive(&s, facetime, sizeof(facetime)));
    assert(cm_phone_lists_text(&s, text, sizeof(text)) && strstr(text, "r.n:n:0\n"));
    static const unsigned char unavailable[] = {0, 5, 0, 0, 0};
    assert(cm_phone_lists_receive(&s, unavailable, sizeof(unavailable)) && !s.recents.count);
    static const unsigned char accept[] = {0x40, 0x40, 0, 11, 0x41, 0x5b, 0, 5, 0, 0, 0};
    assert(cm_phone_command(3, 0, out, sizeof(out)) == sizeof(accept) &&
           !memcmp(out, accept, sizeof(accept)));
    assert(cm_phone_command(4, 0, out, sizeof(out)) == 11 && out[5] == 0x5c);
    assert(cm_phone_command(1, 1, out, sizeof(out)) == 11 && out[5] == 0x60 && out[10] == 1);
    assert(cm_phone_command(2, 1, out, sizeof(out)) == 11 && out[5] == 0x5f);
    assert(cm_phone_command(5, 0, out, sizeof(out)) == 6 && out[5] == 0x5d);
    assert(!cm_phone_command(0, 0, out, sizeof(out)) && !cm_phone_command(1, 2, out, sizeof(out)));
}
static void bus(void) {
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address = {0};
    socklen_t size = sizeof(address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)) &&
           !listen(listener, 1));
    assert(!getsockname(listener, (struct sockaddr *)&address, &size));
    struct cluster_bus b;
    assert(cluster_bus_init(&b));
    b.port = ntohs(address.sin_port);
    assert(cluster_bus_publish(&b, 0x40, "r.n:n:0\n", 8));
    assert(cluster_bus_publish(&b, 0x41, "signal:n:3\n", 11));
    cluster_bus_tick(&b, 10);
    int peer = accept(listener, NULL, NULL);
    assert(peer >= 0);
    for (unsigned i = 0; i < 100 && !b.connected; ++i) {
        usleep(1000);
        cluster_bus_tick(&b, 20 + i);
    }
    assert(b.connected && (fcntl(b.fd, F_GETFL, 0) & O_NONBLOCK) &&
           (fcntl(b.fd, F_GETFD, 0) & FD_CLOEXEC));
    unsigned char frames[51];
    assert(recv(peer, frames, sizeof(frames), MSG_WAITALL) == sizeof(frames));
    assert(frames[9] == 0x40 && frames[33] == 0x41 && frames[10] == 5);
    static const unsigned char command[] = {0x43, 0x50, 0x48, 0x42, 0, 0, 0, 1, 1,
                                            0x17, 2,    0,    0,    0, 0, 2, 3, 0};
    unsigned char out[2];
    for (size_t i = 0; i < sizeof(command); ++i) {
        assert(send(peer, command + i, 1, 0) == 1);
        usleep(1000);
        cluster_bus_tick(&b, 100 + i);
        if (i + 1 < sizeof(command)) {
            assert(!cluster_bus_phone_command(&b, 100 + i, out));
        }
    }
    for (unsigned i = 0; i < 100 && !b.phone_command_count; ++i) {
        usleep(1000);
        cluster_bus_tick(&b, 200);
    }
    assert(cluster_bus_phone_command(&b, 200, out) && out[0] == 3 && out[1] == 0);
    assert(!cluster_bus_phone_command(&b, 200, out));
    assert(send(peer, command, sizeof(command), 0) == sizeof(command));
    usleep(20000);
    cluster_bus_tick(&b, 300);
    assert(b.phone_command_count == 1 && !cluster_bus_phone_command(&b, 1301, out));
    assert(send(peer, command, sizeof(command), 0) == sizeof(command));
    usleep(20000);
    cluster_bus_tick(&b, 1400);
    cluster_bus_phone_clear_commands(&b);
    assert(!cluster_bus_phone_command(&b, 1400, out));
    assert(send(peer, command, 8, 0) == 8);
    usleep(20000);
    cluster_bus_tick(&b, 1500);
    assert(b.header_used == 8);
    cluster_bus_session_reset(&b);
    assert(b.fd < 0 && !b.header_used && !b.command_used && !b.phone_command_count);
    close(peer);
    cluster_bus_tick(&b, 1600);
    peer = accept(listener, NULL, NULL);
    assert(peer >= 0);
    for (unsigned i = 0; i < 100 && !b.connected; ++i) {
        usleep(1000);
        cluster_bus_tick(&b, 1601 + i);
    }
    assert(b.connected && !b.phone_command_count);
    assert(recv(peer, frames, sizeof(frames), MSG_WAITALL) == sizeof(frames));
    close(peer);
    cluster_bus_tick(&b, 1800);
    assert(!b.phone_command_count);
    cluster_bus_close(&b);
    close(listener);
}
int main(void) {
    lists();
    bus();
    puts("VC phone: literal list/command vectors, split/shrink/reject, FaceTime isolation, CPHB "
         "fragmented commands, expiry and positive fcntl PASS");
    return 0;
}
