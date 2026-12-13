#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/cluster/playback_bus.h"
#include "../src/carplay_manager/airplay/clock.h"
#include "../src/carplay_manager/session/event.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static void pump(struct cluster_bus *b, struct playback_bus *p) {
    uint64_t now = airplay_clock_now_ms();
    cluster_bus_tick(b, now);
    playback_bus_tick(p, now);
    struct timespec delay = {0, 10000000};
    nanosleep(&delay, NULL);
}
static void connect_hmi(struct cluster_bus *b, struct playback_bus *p) {
    assert(cluster_bus_init(b));
    playback_bus_init(p, b);
    playback_bus_park(p, 1);
    assert(!playback_bus_allowed(p));
    uint64_t end = airplay_clock_now_ms() + 10000;
    while (!p->ready && airplay_clock_now_ms() < end) {
        pump(b, p);
    }
    assert(p->ready && playback_bus_allowed(p));
}
static struct cp_playback_command command(const char *path, enum ap_playback_message message,
                                          unsigned char *data) {
    FILE *f = fopen(path, "rb");
    assert(f);
    size_t n = fread(data, 1, 8192, f);
    assert(n && !ferror(f));
    fclose(f);
    struct cp_playback_command c = {.message = message};
    assert(bp_open(&c.inner, data, n));
    return c;
}
static unsigned rpc(struct cluster_bus *b, struct playback_bus *p, const char *path,
                    enum ap_playback_message type, uint64_t key) {
    unsigned char data[8192];
    struct cp_playback_command c = command(path, type, data);
    unsigned status = playback_bus_command(p, key, type == AP_PLAYBACK_MESSAGE_AUDIO_ONLY ? 0 : 3,
                                           &c, airplay_clock_now_ms());
    uint64_t end = airplay_clock_now_ms() + 8000;
    while (!status && airplay_clock_now_ms() < end) {
        pump(b, p);
        status = playback_bus_poll(p, key, airplay_clock_now_ms());
    }
    assert(status);
    return status;
}
static int emit(void *context, const unsigned char *header, size_t head, const unsigned char *body,
                size_t size, uint64_t *boundary) {
    FILE *f = context;
    assert(fwrite(header, 1, head, f) == head && fwrite(body, 1, size, f) == size);
    *boundary = head + size;
    return 1;
}
static void save_reply(struct playback_bus *p, uint64_t key, const char *folder, const char *name) {
    const unsigned char *body;
    uint64_t stream, boundary;
    assert(!playback_bus_take_reply(p, key + 1, &body, &stream));
    size_t n = playback_bus_take_reply(p, key, &body, &stream);
    assert(n && stream == 3);
    char path[1024], header[512];
    assert(snprintf(path, sizeof(path), "%s/%s", folder, name) > 0);
    FILE *f = fopen(path, "wb");
    assert(f);
    struct cp_event_state events = {0};
    assert(cp_event_queue_playback(header, sizeof(header), cp_event_next(&events), stream, body, n,
                                   emit, f, &boundary) == CP_EVENT_QUEUED);
    assert(!fclose(f));
    assert(!playback_bus_take_reply(p, key, &body, &stream));
}
static void save_event(struct cluster_bus *b, struct playback_bus *p, const char *folder,
                       const char *name) {
    const unsigned char *body;
    uint64_t stream, boundary;
    size_t n = 0;
    uint64_t end = airplay_clock_now_ms() + 2000;
    while (!(n = playback_bus_take_event(p, &body, &stream)) && airplay_clock_now_ms() < end) {
        pump(b, p);
    }
    assert(n && stream == 3);
    char path[1024], header[512];
    assert(snprintf(path, sizeof(path), "%s/%s", folder, name) > 0);
    FILE *f = fopen(path, "wb");
    assert(f);
    struct cp_event_state events = {0};
    assert(cp_event_queue_playback(header, sizeof(header), cp_event_next(&events), stream, body, n,
                                   emit, f, &boundary) == CP_EVENT_QUEUED);
    assert(!fclose(f));
}
static void stale_event(struct cluster_bus *b, struct playback_bus *p, uint64_t epoch) {
    unsigned char frame[CPP_REPLY_BYTES] = {0};
    for (unsigned i = 0; i < 8; ++i) {
        frame[CPP_SCOPE_OFFSET + 7 - i] = (unsigned char)(p->scope >> (8 * i));
        frame[CPP_SERIAL_OFFSET + 7 - i] = (unsigned char)(epoch >> (8 * i));
    }
    frame[CPP_OPCODE_OFFSET + 3] = CPP_EVENT_ERROR;
    b->playback_event(b->playback_context, frame);
}
int main(int argc, char **argv) {
    assert(argc == 14);
    struct cluster_bus a, b;
    struct playback_bus first, second;
    connect_hmi(&a, &first);
    assert(rpc(&a, &first, argv[1], AP_PLAYBACK_MESSAGE_INSERT_ITEM, 1) == 200);
    uint64_t before_serial = first.serial, before_item = first.item_serial;
    for (unsigned i = 0; i < 9; ++i) {
        assert(rpc(&a, &first, argv[8], AP_PLAYBACK_MESSAGE_SET_PROPERTY, 100 + i) == 200);
        assert(first.serial == before_serial && first.item_serial == before_item && !first.pending);
        const unsigned char *body;
        uint64_t stream;
        assert(!playback_bus_take_reply(&first, 100 + i, &body, &stream));
    }
    assert(rpc(&a, &first, argv[2], AP_PLAYBACK_MESSAGE_SET_RATE, 2) == 200);
    uint64_t end = airplay_clock_now_ms() + 3000, key = 3;
    unsigned status;
    do {
        status = rpc(&a, &first, argv[3], AP_PLAYBACK_MESSAGE_SEEK, key++);
    } while (status == 503 && airplay_clock_now_ms() < end);
    assert(status == 200);
    save_event(&a, &first, argv[13], "playing");
    assert(rpc(&a, &first, argv[4], AP_PLAYBACK_MESSAGE_REQUEST_UI, key++) == 200);
    assert(rpc(&a, &first, argv[12], AP_PLAYBACK_MESSAGE_SET_RATE, key++) == 200);
    save_event(&a, &first, argv[13], "paused");
    assert(rpc(&a, &first, argv[4], AP_PLAYBACK_MESSAGE_REQUEST_UI, key++) == 200);
    assert(rpc(&a, &first, argv[2], AP_PLAYBACK_MESSAGE_SET_RATE, key++) == 200);
    save_event(&a, &first, argv[13], "resumed");
    /* save_reply below still refers to the seek request; UI has no response body. */
    assert(rpc(&a, &first, argv[3], AP_PLAYBACK_MESSAGE_SEEK, key++) == 200);
    save_reply(&first, key - 1, argv[13], "seek");
    assert(rpc(&a, &first, argv[6], AP_PLAYBACK_MESSAGE_INFO, key++) == 200);
    save_reply(&first, key - 1, argv[13], "info");
    assert(rpc(&a, &first, argv[7], AP_PLAYBACK_MESSAGE_PROPERTY, key++) == 200);
    save_reply(&first, key - 1, argv[13], "property");
    assert(rpc(&a, &first, argv[8], AP_PLAYBACK_MESSAGE_PROPERTY, key++) == 200);
    save_reply(&first, key - 1, argv[13], "unknown-property");
    assert(rpc(&a, &first, argv[9], AP_PLAYBACK_MESSAGE_INFO, key++) == 200);
    const unsigned char *body;
    uint64_t stream;
    assert(!playback_bus_take_reply(&first, key - 1, &body, &stream));
    assert(rpc(&a, &first, argv[10], AP_PLAYBACK_MESSAGE_INFO, key++) == 400);
    assert(rpc(&a, &first, argv[5], AP_PLAYBACK_MESSAGE_INSERT_ITEM, key++) == 400);
    /* A new real TCP client preempts the old Java socket and owns a new scope. */
    assert(rpc(&a, &first, argv[6], AP_PLAYBACK_MESSAGE_INFO, key++) == 200);
    cluster_bus_session_reset(&a);
    playback_bus_tick(&first, airplay_clock_now_ms());
    save_event(&a, &first, argv[13], "bridge-error");
    connect_hmi(&b, &second);
    cluster_bus_close(&a);
    assert(!playback_bus_allowed(&first));
    assert(!playback_bus_take_reply(&first, key - 1, &body, &stream));
    assert(first.scope != second.scope);
    assert(rpc(&a, &first, argv[2], AP_PLAYBACK_MESSAGE_SET_RATE, key++) == 503);
    assert(rpc(&b, &second, argv[6], AP_PLAYBACK_MESSAGE_INFO, 1) == 200);
    save_reply(&second, 1, argv[13], "reconnected");
    assert(rpc(&b, &second, argv[1], AP_PLAYBACK_MESSAGE_INSERT_ITEM, 2) == 200);
    assert(rpc(&b, &second, argv[2], AP_PLAYBACK_MESSAGE_SET_RATE, 3) == 200);
    end = airplay_clock_now_ms() + 3000;
    key = 4;
    do {
        status = rpc(&b, &second, argv[3], AP_PLAYBACK_MESSAGE_SEEK, key++);
    } while (status == 503 && airplay_clock_now_ms() < end);
    assert(status == 200);
    save_reply(&second, key - 1, argv[13], "seek-reopened");
    uint64_t old_epoch = second.item_serial;
    assert(rpc(&b, &second, argv[11], AP_PLAYBACK_MESSAGE_INSERT_ITEM, key++) == 200);
    assert(rpc(&b, &second, argv[6], AP_PLAYBACK_MESSAGE_INFO, key++) == 200);
    save_reply(&second, key - 1, argv[13], "replaced");
    stale_event(&b, &second, old_epoch);
    assert(!playback_bus_take_event(&second, &body, &stream));
    assert(rpc(&b, &second, argv[4], AP_PLAYBACK_MESSAGE_REQUEST_UI, key++) == 503);
    playback_bus_park(&second, 0);
    assert(!playback_bus_allowed(&second));
    assert(rpc(&b, &second, argv[2], AP_PLAYBACK_MESSAGE_SET_RATE, key++) == 403);
    assert(rpc(&b, &second, argv[4], AP_PLAYBACK_MESSAGE_REQUEST_UI, key++) == 403);
    /* Keep pumping the permission heartbeat until Java has closed the stock session. */
    end = airplay_clock_now_ms() + 200;
    while (airplay_clock_now_ms() < end) {
        pump(&b, &second);
    }
    assert(rpc(&b, &second, argv[4], AP_PLAYBACK_MESSAGE_STOP, key++) == 200);
    assert(rpc(&b, &second, argv[4], AP_PLAYBACK_MESSAGE_AUDIO_ONLY, key++) == 200);
    assert(rpc(&b, &second, argv[1], AP_PLAYBACK_MESSAGE_INSERT_ITEM, key++) == 200);
    assert(second.item_serial);
    assert(rpc(&b, &second, argv[4], AP_PLAYBACK_MESSAGE_AUDIO_ONLY, key++) == 200);
    assert(!second.item_serial && !second.stream);
    /* An explicit native failure is reported once, without inventing a network cause. */
    playback_bus_park(&second, 1);
    assert(rpc(&b, &second, argv[1], AP_PLAYBACK_MESSAGE_INSERT_ITEM, key++) == 200);
    assert(rpc(&b, &second, argv[2], AP_PLAYBACK_MESSAGE_SET_RATE, key++) == 200);
    save_event(&b, &second, argv[13], "native-error");
    assert(!playback_bus_take_event(&second, &body, &stream));
    /* Native URL binding and VideoContext arrive, but no display ACK comes on
     * the fourth session. Revoke health/permission despite the requested context. */
    playback_bus_park(&second, 1);
    assert(rpc(&b, &second, argv[1], AP_PLAYBACK_MESSAGE_INSERT_ITEM, key++) == 200);
    assert(rpc(&b, &second, argv[2], AP_PLAYBACK_MESSAGE_SET_RATE, key++) == 200);
    end = airplay_clock_now_ms() + 3000;
    do {
        status = rpc(&b, &second, argv[3], AP_PLAYBACK_MESSAGE_SEEK, key++);
    } while (status == 503 && airplay_clock_now_ms() < end);
    assert(status == 200); // bound native ID alone cannot satisfy presentation readiness
    end = airplay_clock_now_ms() + CPP_ACK_TIMEOUT_MS;
    while (playback_bus_allowed(&second) && airplay_clock_now_ms() < end) {
        pump(&b, &second);
    }
    assert(second.allowed && !playback_bus_allowed(&second) && !second.ready);
    save_event(&b, &second, argv[13], "display-error");
    assert(!playback_bus_take_event(&second, &body, &stream));
    playback_bus_reset(&second);
    cluster_bus_flush(&b);
    cluster_bus_close(&b);
    puts("PLAYBACK_MANAGER_PASS");
    return 0;
}
