#include "../src/carplay_manager/session/event.h"
#include <assert.h>
#include <string.h>
struct fixture {
    struct cp_event_state events;
    char trace[8];
    unsigned used, emits;
};
static int emit(void *context, const unsigned char *header, size_t head, const unsigned char *body,
                size_t size, uint64_t *boundary) {
    static const char expected[] = "POST /command RTSP/1.0\r\nCSeq: 7\r\nContent-Length: "
                                   "3\r\nContent-Type: application/x-apple-binary-plist\r\n\r\n";
    struct fixture *f = context;
    assert(head == sizeof(expected) - 1 && !memcmp(header, expected, head));
    assert(size == 3 && !memcmp(body, "abc", size));
    ++f->emits;
    *boundary = 100 + head + size;
    return 1;
}
static int written(void *context, enum cp_event_kind kind) {
    struct fixture *f = context;
    f->trace[f->used++] = kind == CP_EVENT_TUNNEL ? 'n' : kind == CP_EVENT_COMMAND ? 'c' : 'v';
    f->trace[f->used] = 0;
    cp_event_retire(&f->events.transaction[kind]);
    return 1;
}
int main(void) {
    const struct {
        const char *text;
        unsigned value;
    } cases[] = {{"", 0},
                 {"0", 0},
                 {"1", 1},
                 {"0007", 7},
                 {"4294967295", 4294967295u},
                 {"4294967296", 0},
                 {"9999999999999999999999999999999999999999", 0},
                 {"-1", 0},
                 {"+7", 0},
                 {" 7", 0},
                 {"7x", 0}};
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        assert(cp_event_parse_cseq(cases[i].text) == cases[i].value);
    }
    struct fixture f = {0};
    for (unsigned i = 1; i <= 7; ++i) {
        assert(cp_event_next(&f.events) == i);
    }
    char header[512];
    uint64_t boundary = 0;
    assert(cp_event_queue(header, sizeof(header), 7, (const unsigned char *)"abc", 3, emit, &f,
                          &boundary) == 1);
    assert(f.emits == 1 && boundary > 103);
    assert(cp_event_queue(header, 8, 7, (const unsigned char *)"abc", 3, emit, &f, &boundary) ==
           -1);
    assert(f.emits == 1);
    f.events.sequence = 4294967295u;
    assert(!cp_event_next(&f.events) && f.events.sequence == 4294967295u);
    memset(&f, 0, sizeof(f));
    static const enum cp_event_kind order[] = {CP_EVENT_TUNNEL, CP_EVENT_COMMAND, CP_EVENT_VIDEO};
    const struct cp_event_delivery_policy delivery = {written, order, 3};
    for (unsigned i = 0; i < 3; ++i) {
        cp_event_begin(&f.events.transaction[i], i + 1, 200);
        f.events.transaction[i].deadline = 300;
    }
    assert(!cp_event_expired(&f.events.transaction[0], 299));
    assert(cp_event_expired(&f.events.transaction[0], 300));
    assert(cp_event_delivered(&f.events, 199, &delivery, &f));
    assert(!f.used && f.events.transaction[0].pending == 1);
    assert(cp_event_delivered(&f.events, 200, &delivery, &f));
    assert(!strcmp(f.trace, "ncv"));
    for (unsigned i = 0; i < 3; ++i) {
        assert(!f.events.transaction[i].pending && !f.events.transaction[i].write_end &&
               !f.events.transaction[i].deadline);
    }
    assert(cp_event_delivered(&f.events, 300, &delivery, &f) && f.used == 3);
    return 0;
}
