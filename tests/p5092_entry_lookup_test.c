#include "../tools/firmware/fileplayer/p5092_entry_lookup.h"
#include <assert.h>

static unsigned copies, drops, replies;
static int fail_copy, seen_client;
static uint64_t seen_id;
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

int main(void) {
    struct fp_entry_lookup lookup = {0};
    const struct fp_lookup_ops ops = {copy, drop, reply};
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
    return 0;
}
