#include "../src/carplay_manager/iap2/iap2_scheduler.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct fixture {
    unsigned artwork, control, phone, vehicle;
};
static int emit(unsigned *count, struct iap2_schedule_message *m, unsigned char value) {
    if (!*count) {
        return 0;
    }
    --*count;
    m->data[0] = value;
    m->size = 1;
    return 1;
}
static int artwork(void *p, struct iap2_schedule_message *m) {
    m->session = 17;
    return emit(&((struct fixture *)p)->artwork, m, 1);
}
static int control(void *p, struct iap2_schedule_message *m) {
    return emit(&((struct fixture *)p)->control, m, 2);
}
static int phone(void *p, struct iap2_schedule_message *m) {
    return emit(&((struct fixture *)p)->phone, m, 3);
}
static int vehicle(void *p, struct iap2_schedule_message *m) {
    return emit(&((struct fixture *)p)->vehicle, m, 4);
}
int main(void) {
    /* Independent wire IDs and full Stop batch, shared by both adapters. */
    static const unsigned ids[] = {0x5000, 0xae00, 0x4157, 0x4154, 0x5200, 0x4170};
    static const unsigned char stops[] = {
        0x40, 0x40, 0,    6,    0x50, 2,    0x40, 0x40, 0,    6,    0xae, 2,    0x40, 0x40,
        0,    6,    0x41, 0x59, 0x40, 0x40, 0,    6,    0x41, 0x56, 0x40, 0x40, 0,    12,
        0x52, 3,    0,    6,    0,    0,    0,    0x10, 0x40, 0x40, 0,    6,    0x41, 0x72};
    unsigned char bytes[128];
    struct fixture f = {1, 1, 1, 1};
    const struct iap2_schedule_sources sources = {&f, artwork, control, phone, vehicle};
    struct iap2_schedule_message m = {bytes, sizeof(bytes), 0, 0};
    struct iap2_scheduler s = {0};
    assert(iap2_scheduler_next(&s, &sources, &m) == 1 && m.session == 17 && bytes[0] == 1);
    assert(!iap2_scheduler_next(&s, &sources, &m));
    iap2_scheduler_complete(&s);
    for (unsigned i = 0; i < 6; ++i) {
        assert(iap2_scheduler_next(&s, &sources, &m) == 1 && m.session == 10);
        assert(((unsigned)bytes[4] << 8 | bytes[5]) == ids[i]);
        assert(s.subscriptions == i && !iap2_scheduler_ready(&s));
        assert(!iap2_scheduler_next(&s, &sources, &m));
        iap2_scheduler_complete(&s);
        iap2_scheduler_complete(&s); /* duplicate idle notification cannot advance */
        assert(s.subscriptions == i + 1);
    }
    for (unsigned i = 2; i <= 4; ++i) {
        assert(iap2_scheduler_next(&s, &sources, &m) == 1 && bytes[0] == i);
        iap2_scheduler_complete(&s);
    }
    assert(iap2_scheduler_ready(&s) && !iap2_scheduler_next(&s, &sources, &m));
    iap2_scheduler_finish(&s);
    assert(iap2_scheduler_next(&s, &sources, &m) == 1 && m.size == sizeof(stops));
    assert(!memcmp(bytes, stops, sizeof(stops)) && !s.stop_done);
    iap2_scheduler_complete(&s);
    assert(s.stop_done && !iap2_scheduler_ready(&s) && !iap2_scheduler_next(&s, &sources, &m));
    /* Finish while a Start is in flight: Stop includes that Start after completion. */
    for (unsigned i = 0; i < 6; ++i) {
        memset(&s, 0, sizeof(s));
        s.subscriptions = i;
        assert(iap2_scheduler_next(&s, &sources, &m) == 1);
        iap2_scheduler_finish(&s);
        assert(!s.stop_done && !iap2_scheduler_next(&s, &sources, &m));
        iap2_scheduler_complete(&s);
        assert(iap2_scheduler_next(&s, &sources, &m) == 1);
        size_t n = (i + 1) * 6 + (i >= 4 ? 6 : 0);
        assert(m.size == n && !memcmp(bytes, stops, n));
        iap2_scheduler_complete(&s);
        assert(s.stop_done);
    }
    memset(&s, 0, sizeof(s));
    iap2_scheduler_finish(&s);
    assert(s.stop_done && !iap2_scheduler_next(&s, &sources, &m));
    memset(&s, 0, sizeof(s));
    m.capacity = 1;
    assert(iap2_scheduler_next(&s, &sources, &m) == -1 && !s.pending && !s.subscriptions);
    m.capacity = sizeof(bytes);
    s.subscriptions = 6;
    f.vehicle = 1;
    assert(iap2_scheduler_next(&s, &sources, &m) == 1 && s.pending == IAP2_SCHEDULE_VEHICLE);
    iap2_scheduler_cancel_vehicle(&s);
    assert(!s.pending && s.subscriptions == 6);
    puts("iAP2 scheduler: priorities, completion, subscription vectors, in-flight finish, Stop "
         "prefixes PASS");
    return 0;
}
