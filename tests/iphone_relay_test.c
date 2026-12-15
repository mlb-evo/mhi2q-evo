#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/cluster/playback_bus.h"
#include "../src/carplay_manager/session/channel.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The Python fixture owns the HTTP client and plist encoder. Exercise the
 * manager's actual socket, command parser, encrypted records and HMI queues. */
static struct cp_channel channel;
static struct cluster_bus bus;
static struct playback_bus player;
static uint64_t now = 100;
static void ack(unsigned serial) {
    unsigned char frame[CPP_REPLY_BYTES] = {0};
    frame[7] = 1;
    frame[15] = serial;
    bus.playback_reply(&player, frame);
}
static unsigned dispatch(const char *file, unsigned key) {
    FILE *f = fopen(file, "rb");
    assert(f);
    unsigned char input[8192];
    struct ap_http_request q;
    size_t n;
    int result = 0;
    while ((n = fread(input, 1, sizeof(input), f))) {
        assert(!result && !channel.sealed_n);
        assert(ap_record_seal(&channel.cipher, input, n, channel.sealed, sizeof(channel.sealed),
                              &channel.sealed_n));
        result = cp_channel_next(&channel, &q);
        assert(result >= 0);
    }
    fclose(f);
    assert(result == CP_CHANNEL_REQUEST);
    struct cp_playback_command c;
    assert(cp_playback_command_parse(cp_channel_data(&channel) + q.head, q.body, &c));
    if (c.message == AP_PLAYBACK_MESSAGE_UNHANDLED_URL) {
        assert(playback_bus_command(&player, key, 4, &c, now) == 404);
    }
    unsigned status = playback_bus_command(&player, key, q.stream_id, &c, now);
    if (q.body > AP_HTTP_MAX) {
        assert(channel.resource);
    }
    cp_channel_consume(&channel, &q);
    assert(!channel.resource && !channel.input_n);
    return status;
}
static void save(const char *name) {
    uint64_t stream = 0;
    const unsigned char *body;
    size_t n = 0;
    for (unsigned i = 0; i < 100 && !n; i++) {
        playback_bus_tick(&player, ++now);
        n = playback_bus_take_event(&player, &body, &stream);
    }
    assert(n && stream == 3);
    FILE *f = fopen(name, "wb");
    assert(f && fwrite(body, 1, n, f) == n);
    fclose(f);
}
int main(int argc, char **argv) {
    assert(argc == 1 || (argc == 2 && !strcmp(argv[1], "redirect")));
    unsigned responses = argc == 2 ? 5 : 4;
    unsigned char key[32] = {0};
    channel.allow_resources = 1;
    cp_channel_secure(&channel, key, key);
    assert(cluster_bus_init(&bus));
    playback_bus_init(&player, &bus);
    bus.connected = player.ready = player.scope = 1;
    playback_bus_park(&player, 1);
    assert(dispatch("item", 1) == 0 && player.relay);
    size_t at = 2 * (CPHB_HEADER_BYTES + CPP_REQUEST_BYTES);
    assert(bus.queued > at);
    printf("%.*s\n", (int)(bus.queued - at), bus.queue + at);
    fflush(stdout);
    ack(1);
    assert(playback_bus_poll(&player, 1, now) == 200);
    assert(dispatch("seek", 2) == 200 && player.relay_seek == 2);
    char line[64];
    for (unsigned i = 1; i <= responses; i++) {
        assert(fgets(line, sizeof(line), stdin));
        save("event");
        char file[32];
        snprintf(file, sizeof(file), "response%u", i);
        assert(dispatch(file, 2 + i) == 200);
        assert(dispatch(file, 2 + i) == 404);
        for (unsigned j = 0; j < 10; j++) {
            playback_bus_tick(&player, ++now);
        }
        puts("sent");
        fflush(stdout);
    }
    ack(2);
    save("ack");
    playback_bus_park(&player, 0);
    assert(!player.relay && dispatch("response4", 10) == 404);
    playback_bus_reset(&player);
    cluster_bus_close(&bus);
    cp_channel_clear(&channel);
    return 0;
}
