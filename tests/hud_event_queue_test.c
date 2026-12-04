/* Production nonblocking event queue with a controlled send boundary. */
#include <sys/socket.h>
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
static int mode, calls;
static unsigned char received[2][48];
static ssize_t queue_send(int fd, const void *bytes, size_t length, int flags) {
    (void)fd;
    (void)flags;
    assert(length == 48);
    if (mode == 0) {
        errno = EAGAIN;
        return -1;
    }
    if (mode == 2) {
        return 47;
    }
    assert(calls < 2);
    memcpy(received[calls++], bytes, length);
    return (ssize_t)length;
}
#define send queue_send
#include "../src/maneuver_render/server.c"
#undef send
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 0;
}
int main(void) {
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    g_server_fd = pair[0];
    cr_cmd_t p = {0};
    p.cmd = EVT_HUD_MAP;
    p.flags = 1;
    p.payload[0] = 17;
    p.payload[28] = 222;
    assert(cr_server_send_event_packet(&p));
    p.payload[0] = 99;
    cr_server_mark_frame_cleared();
    assert(g_event_count == 2);
    mode = 1;
    flush_event_queue();
    assert(calls == 2 && !g_event_count);
    assert(received[0][0] == 0x84 && received[0][2] == 17 && received[0][30] == 222);
    assert(received[1][0] == 0x83);
    mode = 0;
    calls = 0;
    assert(cr_server_send_event_packet(&p));
    cr_server_mark_frame_cleared();
    p.payload[0] = 55;
    assert(cr_server_send_event_packet(&p));
    assert(g_event_count == 2);
    mode = 1;
    flush_event_queue();
    assert(calls == 2 && received[0][0] == 0x83 && received[1][2] == 55);
    mode = 0;
    for (int i = 0; i < EVENT_QUEUE_SIZE; i++) {
        send_event(EVT_READY);
    }
    assert(!cr_server_send_event_packet(&p) && g_server_fd >= 0 &&
           g_event_count == EVENT_QUEUE_SIZE);
    clear_event_queue();
    mode = 2;
    assert(!cr_server_send_event_packet(&p));
    assert(g_server_fd == -1 && g_peer_closed && !g_event_count);
    close(pair[1]);
    return 0;
}
