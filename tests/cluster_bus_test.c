#include "../src/carplay_manager/cluster/cluster_bus.h"
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
static void bus_replay(void) {
    int listener = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a = {0};
    socklen_t size = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(listener >= 0 && !setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)));
    assert(!bind(listener, (struct sockaddr *)&a, sizeof(a)) && !listen(listener, 1));
    assert(!getsockname(listener, (struct sockaddr *)&a, &size));
    struct cluster_bus b;
    assert(cluster_bus_init(&b));
    b.port = ntohs(a.sin_port);
    /* Published while disconnected: kept as sticky, replayed on connect. */
    assert(cluster_bus_publish(&b, CPHB_EVT_RGD_UPDATE, "@x\nk:n:1\n", 9));
    int peer = -1;
    for (unsigned i = 0; i < 200 && (peer < 0 || !b.connected); ++i) {
        cluster_bus_tick(&b, i * 10);
        struct pollfd p = {listener, POLLIN, 0};
        if (peer < 0 && poll(&p, 1, 5) > 0) {
            peer = accept(listener, NULL, NULL);
        }
    }
    assert(peer >= 0 && b.connected);
    cluster_bus_tick(&b, 3000);
    unsigned char frame[64];
    const unsigned char sticky[] = {0x43, 0x50, 0x48, 0x42, 0, 0, 0, 0, 0, 0x20, 5, 0, 0, 0, 0, 9};
    assert(recv(peer, frame, 25, MSG_WAITALL) == 25);
    assert(!memcmp(frame, sticky, sizeof(sticky)) && !memcmp(frame + 16, "@x\nk:n:1\n", 9));
    /* CMD_SYNC_REQ -> SYNC_BEGIN, sticky replay, SYNC_END. */
    const unsigned char sync[] = {0x43, 0x50, 0x48, 0x42, 0, 0, 0, 7, 1, 0, 0, 0, 0, 0, 0, 0};
    assert(send(peer, sync, sizeof(sync), 0) == (ssize_t)sizeof(sync));
    usleep(20000);
    cluster_bus_tick(&b, 3010);
    assert(recv(peer, frame, 16, MSG_WAITALL) == 16 && frame[9] == 2 && frame[7] == 1);
    assert(recv(peer, frame, 25, MSG_WAITALL) == 25 && frame[9] == 0x20 && frame[10] == 5);
    assert(recv(peer, frame, 16, MSG_WAITALL) == 16 && frame[9] == 3);
    /* Live publish is sticky without the replay flag. */
    assert(cluster_bus_publish(&b, CPHB_EVT_RGD_UPDATE, "@y\n", 3));
    cluster_bus_tick(&b, 3020);
    assert(recv(peer, frame, 19, MSG_WAITALL) == 19 && frame[9] == 0x20 && frame[10] == 1 &&
           !memcmp(frame + 16, "@y\n", 3));
    /* Binary guidance scene is sticky; liveness is a non-sticky binary signal. */
    const unsigned char scene[] = {0, 0, 0, 1, 0xC3, 0x0A, 0x3A, 0x00};
    const unsigned char alive[] = {0, 0, 0, 1};
    assert(cluster_bus_publish(&b, CPHB_EVT_GUIDANCE_SCENE, scene, sizeof(scene)));
    assert(cluster_bus_signal(&b, CPHB_EVT_GUIDANCE_ALIVE, alive, sizeof(alive)));
    assert(!cluster_bus_signal(&b, CPHB_EVT_GUIDANCE_ALIVE, alive, 3));
    assert(!cluster_bus_signal(&b, CPHB_EVT_RGD_UPDATE, alive, sizeof(alive)));
    cluster_bus_tick(&b, 3021);
    assert(recv(peer, frame, 24, MSG_WAITALL) == 24 && frame[8] == 0 && frame[9] == 0x21 &&
           frame[10] == 3 && frame[15] == 8 && !memcmp(frame + 16, scene, sizeof(scene)));
    assert(recv(peer, frame, 20, MSG_WAITALL) == 20 && frame[9] == 0x22 && frame[10] == 2 &&
           frame[15] == 4 && !memcmp(frame + 16, alive, sizeof(alive)));
    /* SYNC replays the RGI text before its scene and never the signal. */
    assert(send(peer, sync, sizeof(sync), 0) == (ssize_t)sizeof(sync));
    usleep(20000);
    cluster_bus_tick(&b, 3022);
    assert(recv(peer, frame, 16, MSG_WAITALL) == 16 && frame[9] == 2);
    assert(recv(peer, frame, 19, MSG_WAITALL) == 19 && frame[9] == 0x20 && frame[10] == 5);
    assert(recv(peer, frame, 24, MSG_WAITALL) == 24 && frame[9] == 0x21 && frame[10] == 7);
    assert(recv(peer, frame, 16, MSG_WAITALL) == 16 && frame[9] == 3);
    /* Peer loss: disconnect, then reconnect after the retry interval. */
    close(peer);
    for (unsigned i = 0; i < 50 && b.connected; ++i) {
        usleep(2000);
        cluster_bus_tick(&b, 3030);
    }
    assert(!b.connected && b.fd < 0 && b.retry_at == 3030 + CLUSTER_BUS_RETRY_MS);
    cluster_bus_close(&b);
    close(listener);
}

int main(void) {
    bus_replay();
    puts("Cluster CPHB: literal frame, sticky/sync replay and reconnect passed");
    return 0;
}
