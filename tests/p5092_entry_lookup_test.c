#include "../src/hook_media/p5092_entry_lookup.h"
#include <assert.h>

static unsigned copies, drops, replies;
static int fail_copy, seen_client;
static uint64_t seen_id, seen_counter;
static void *seen_bus, *seen_url;

static void copy(struct fp_native_string *out, const void *unicode) {
    copies++;
    out->storage = (void *)unicode;
    out->value = fail_copy ? NULL : (void *)unicode;
}
static void drop(struct fp_native_string *value) {
    assert(value->storage);
    drops++;
}
static void reply(void *bus, int client, uint64_t id, const struct fp_native_string *url) {
    replies++;
    seen_bus = bus;
    seen_client = client;
    seen_id = id;
    seen_url = url->value;
}
static void fence(void *bus, int client, uint64_t request, uint64_t counter) {
    seen_bus = bus;
    seen_client = client;
    seen_id = request;
    seen_counter = counter;
}

int main(void) {
    struct fp_entry_lookup lookup = {0};
    const struct fp_lookup_ops ops = {copy, drop, reply, fence};
    int wrappers[FP_LOOKUP_CAPACITY + 1], urls[2], bus;
    uint64_t id = UINT64_C(0x8000000100000007);
    size_t i;
    assert(fp_lookup_capture(&lookup, &ops, &wrappers[0], id, &urls[0]));
    assert(fp_lookup_reply(&lookup, &ops, &wrappers[0], id, id, id, &bus, 123));
    assert(replies == 1 && seen_id == id && seen_bus == &bus && seen_client == 123 &&
           seen_url == &urls[0]);
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[1], id, id, id, &bus, 123));
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[0], id + 1, id, id, &bus, 123));
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[0], id, id + 1, id, &bus, 123));
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[0], id, id, id + 1, &bus, 123));
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[0], id, id, id, NULL, 123));
    assert(replies == 1);

    assert(fp_lookup_capture(&lookup, &ops, &wrappers[0], id + 1, &urls[1]));
    assert(drops == 1);
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[0], id, id, id, &bus, 123));
    assert(fp_lookup_reply(&lookup, &ops, &wrappers[0], id + 1, id + 1, id + 1, &bus, 124));
    assert(seen_url == &urls[1] && seen_client == 124);
    fail_copy = 1;
    assert(!fp_lookup_capture(&lookup, &ops, &wrappers[0], id + 2, &urls[0]));
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[0], id + 1, id + 1, id + 1, &bus, 124));
    assert(drops == 3); /* old tuple and partial failed copy were released */
    fail_copy = 0;

    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        assert(fp_lookup_capture(&lookup, &ops, &wrappers[i], id, &urls[0]));
    }
    assert(!fp_lookup_capture(&lookup, &ops, &wrappers[FP_LOOKUP_CAPACITY], id, &urls[1]));
    fp_lookup_forget(&lookup, &ops, &wrappers[0]);
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[0], id, id, id, &bus, 123));
    assert(fp_lookup_capture(&lookup, &ops, &wrappers[FP_LOOKUP_CAPACITY], id, &urls[1]));
    /* A null URL retires an existing tuple instead of keeping a stale pairing. */
    assert(!fp_lookup_capture(&lookup, &ops, &wrappers[1], id, NULL));
    assert(!fp_lookup_reply(&lookup, &ops, &wrappers[1], id, id, id, &bus, 123));
    fp_lookup_clear(&lookup, &ops);
    fp_lookup_clear(&lookup, &ops);
    assert(copies == drops);
    /* Literal private protocol vectors, independent of entry_protocol.h. */
    assert(fp_lookup_capture(&lookup, &ops, &wrappers[0], 1, &urls[0]));
    assert(fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x4350465100000009), &bus,
                            123));
    assert(seen_id == UINT64_C(0x4350465100000009) && seen_counter == 1 && seen_client == 123 &&
           seen_bus == &bus);
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x4350465200000009),
                             &wrappers[0], 123));
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x4350465200000009), &bus,
                             124));
    assert(fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x4350465200000009), &bus,
                            123));
    assert(seen_id == UINT64_C(0x4350465200000009) && seen_url == &urls[0]);
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x4350465200000009), &bus,
                             123));
    assert(fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046510000000a), &bus,
                            123));
    assert(fp_lookup_capture(&lookup, &ops, &wrappers[0], 2, &urls[1]));
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 2, 2, UINT64_C(0x435046520000000a), &bus,
                             123));
    /* Native reset and same ID/URL: a fresh nonce replaces the old ticket. */
    assert(fp_lookup_capture(&lookup, &ops, &wrappers[0], 1, &urls[0]));
    assert(fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046510000000b), &bus,
                            123));
    assert(fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046510000000c), &bus,
                            123));
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046520000000b), &bus,
                             123));
    assert(fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046520000000c), &bus,
                            123));
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 0, UINT64_C(0x435046510000000d), &bus,
                             123));
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        assert(fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046510000000d),
                                &bus, (int)i));
    }
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046510000000d), &bus,
                             FP_LOOKUP_CAPACITY));
    fp_lookup_forget(&lookup, &ops, &wrappers[0]);
    assert(fp_lookup_capture(&lookup, &ops, &wrappers[0], 1, &urls[0]));
    assert(!fp_lookup_ticket(&lookup, &ops, &wrappers[0], 1, 1, UINT64_C(0x435046520000000d), &bus,
                             0));
    fp_lookup_clear(&lookup, &ops);
    assert(copies == drops);
    return 0;
}
