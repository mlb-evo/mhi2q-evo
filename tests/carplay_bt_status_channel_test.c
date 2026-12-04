#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/common/carplay_bt_channel.h"
#include <assert.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static uint64_t now = 1000;
static void pump(struct cp_bt_channel *c) {
    assert(cp_bt_channel_pump(c, ++now) != CP_BT_CHANNEL_FAILED);
}
int main(void) {
    struct cp_process_identity self;
    assert(cp_process_identity_read(getpid(), &self));
    int fd[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd));
    struct cp_bt_channel server, client;
    assert(cp_bt_channel_init(&server, fd[0], CP_BT_CHANNEL_SERVER, geteuid()));
    assert(cp_bt_channel_init(&client, fd[1], CP_BT_CHANNEL_CLIENT, geteuid()));
    struct cp_bt_bootstrap b = {0};
    memset(b.token, 'a', sizeof(b.token));
    b.ip[0] = 192;
    b.device[0] = 2;
    b.address[0] = 4;
    b.serial_size = 1;
    b.serial[0] = 'S';
    assert(cp_bt_channel_offer(&client, 7, &b));
    pump(&client);
    pump(&server);
    assert(server.state == CP_BT_CHANNEL_OFFERED && cp_bt_channel_accept(&server, ++now));
    pump(&server);
    pump(&client);
    assert(client.state == CP_BT_CHANNEL_ACTIVE && !client.listener_ready);
    struct cp_bt_listener l = {0};
    l.pid = 4242;
    l.launch = 11;
    l.port = 7000;
    l.public_key[0] = 1;
    assert(!cp_bt_channel_listener(&client, &l, 1));
    assert(cp_bt_channel_listener(&server, &l, 1));
    assert(cp_bt_channel_heartbeat(&client));
    pump(&client);
    pump(&server);
    assert(server.heartbeat_due);
    pump(&client);
    assert(client.listener_ready && client.listener.port == 7000 && client.awaiting_heartbeat);
    pump(&server);
    pump(&client);
    assert(!client.awaiting_heartbeat);
    struct cp_bt_listener down = l;
    down.port = 0;
    memset(down.public_key, 0, sizeof(down.public_key));
    assert(cp_bt_channel_listener(&server, &down, 0));
    pump(&server);
    pump(&client);
    assert(!client.listener_ready && client.listener.launch == 11);
    assert(!cp_bt_channel_listener(&server, &l, 1));
    l.launch = 12;
    l.pid = 4343;
    assert(cp_bt_channel_listener(&server, &l, 1));
    pump(&server);
    pump(&client);
    assert(client.listener_ready && client.listener.pid == 4343 && client.listener.launch == 12);
    struct cp_bt_message replay = {0};
    replay.opcode = CP_BT_LISTENING;
    replay.generation = 7;
    replay.sequence = server.tx_sequence + 1;
    replay.listener = l;
    replay.listener.launch = 11;
    unsigned char bytes[CP_BT_FRAME_MAX_BYTES];
    size_t size = cp_bt_encode(&replay, bytes, sizeof(bytes));
    assert(size && send(fd[0], bytes, size, 0) == (ssize_t)size);
    assert(cp_bt_channel_pump(&client, ++now) == CP_BT_CHANNEL_FAILED && !client.listener_ready &&
           !client.listener.launch);
    close(fd[0]);
    close(fd[1]);
    return 0;
}
