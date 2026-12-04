#include "../src/carplay_manager/session/streams.h"
#include <assert.h>
#include <string.h>
#include "fixtures/airplay-session.inc"
static void test_ids(void) {
    struct cp_stream_ids ids;
    cp_stream_ids_clear(&ids);
    assert(!cp_stream_ids_used(&ids, 0));
    for (uint64_t i = 0; i < CP_STREAM_EPOCH_IDS; ++i) {
        assert(cp_stream_ids_reserve(&ids, 1000 + i));
    }
    /* Full: nothing is evicted, reserved identities stay used. */
    assert(!cp_stream_ids_reserve(&ids, 7) && !cp_stream_ids_used(&ids, 7));
    assert(cp_stream_ids_used(&ids, 1000) && cp_stream_ids_used(&ids, 1031) &&
           ids.count == CP_STREAM_EPOCH_IDS);
    cp_stream_ids_clear(&ids);
    assert(!ids.count && !cp_stream_ids_used(&ids, 1000));
}
struct lanes_fixture {
    unsigned known[3], active[3], closed;
    int unsupported_video;
    char closes[8];
};
static int lanes_lane(void *context, const struct cp_stream_selector *selector) {
    uint64_t type = selector->type;
    const struct lanes_fixture *f = context;
    return type == 110 && !f->unsupported_video ? 0 : type == 100 ? 1 : type == 101 ? 2 : -1;
}
static uint64_t lanes_identity(void *context, int lane, uint64_t type, unsigned *known) {
    const struct lanes_fixture *f = context;
    (void)type;
    *known = f->known[lane];
    return (uint64_t)lane + 1u;
}
static unsigned lanes_close(void *context, int lane, uint64_t type) {
    struct lanes_fixture *f = context;
    struct cp_stream_selector selector = {.type = type};
    assert(lanes_lane(f, &selector) == lane);
    f->closes[f->closed++] = (char)('0' + lane);
    f->closes[f->closed] = 0;
    return f->active[lane];
}
static unsigned lanes_vector(struct lanes_fixture *f, const unsigned char *bytes, size_t size) {
    static const struct cp_teardown_lanes lanes = {lanes_lane, lanes_identity, lanes_close};
    struct bp_view view;
    unsigned array;
    struct cp_stream_selector selectors[4];
    assert(bp_open(&view, bytes, size) && bp_dict(&view, view.root, "streams", &array));
    return cp_stream_teardown(&view, array, selectors, 4, &lanes, f);
}
static void test_teardown_lanes(void) {
    struct lanes_fixture f = {{1, 1, 1}, {1, 0, 1}, 0, 0, {0}};
    /* 101/3, 110/1, 100/2, 101/3: request order, repeated type once. */
    assert(lanes_vector(&f, select_valid, sizeof(select_valid)) == 200 && !strcmp(f.closes, "201"));
    memset(f.closes, 0, sizeof(f.closes));
    f.closed = 0;
    /* A supplied ID must match the last established identity. */
    assert(lanes_vector(&f, select_bad_id, sizeof(select_bad_id)) == 400 && !f.closed);
    f.known[2] = 0;
    assert(lanes_vector(&f, select_valid, sizeof(select_valid)) == 400 && !f.closed);
    /* An absent ID selects the current lane even without a known identity. */
    f.known[0] = 0;
    assert(lanes_vector(&f, select_missing_id, sizeof(select_missing_id)) == 200 &&
           !strcmp(f.closes, "0"));
    f.closed = 0;
    f.unsupported_video = 1;
    assert(lanes_vector(&f, select_missing_id, sizeof(select_missing_id)) == 461 && !f.closed);
    assert(lanes_vector(&f, select_empty, sizeof(select_empty)) == 400 && !f.closed);
    f.unsupported_video = 0;
    assert(lanes_vector(&f, select_bad_type, sizeof(select_bad_type)) == 400 && !f.closed);
}
static uint64_t item_value(const struct bp_view *v, unsigned item, const char *key) {
    unsigned object;
    uint64_t value;
    assert(bp_dict(v, item, key, &object) && bp_uint(v, object, &value));
    return value;
}
static unsigned item_fields(struct bp_writer *w, const struct setup_stream *stream, unsigned fields,
                            struct bp_view *v, unsigned *item) {
    unsigned kind;
    size_t count, n;
    bp_init(w);
    int object = cp_setup_reply_item(w, stream, fields, 1);
    assert(object >= 0 && bp_finish(w, (unsigned)object, &n) && bp_open(v, w->bytes, n));
    *item = v->root;
    assert(bp_object_info(v, *item, &kind, &count) && kind == BP_DICTIONARY);
    return (unsigned)count;
}
static void test_reply_item(void) {
    static struct bp_writer w;
    struct bp_view v;
    unsigned item, object;
    struct setup_stream audio = {
        .type = 100, .id = 7, .format = 0x10, .data_port = 7000, .control_port = 7001};
    /* Wired PCM: type, dataPort, controlPort; no connection ID. */
    assert(item_fields(&w, &audio, CP_SETUP_REPLY_CONTROL_PORT, &v, &item) == 3);
    assert(item_value(&v, item, "type") == 100 && item_value(&v, item, "dataPort") == 7000 &&
           item_value(&v, item, "controlPort") == 7001 &&
           !bp_dict(&v, item, "streamConnectionID", &object));
    /* Wireless audio adds the connection ID. */
    assert(item_fields(&w, &audio, CP_SETUP_REPLY_CONTROL_PORT | CP_SETUP_REPLY_CONNECTION_ID, &v,
                       &item) == 4);
    assert(item_value(&v, item, "streamConnectionID") == 7);
    /* Screens: type and dataPort only. */
    struct setup_stream screen = {
        .type = 110, .id = 9, .connection_id_present = 1, .data_port = 7100};
    assert(item_fields(&w, &screen, 0, &v, &item) == 2 && item_value(&v, item, "type") == 110 &&
           item_value(&v, item, "dataPort") == 7100);
    /* Type130: streamID, and the connection ID only when the request had one. */
    struct setup_stream data = {.type = 130, .id = 11, .seed = 99, .data_port = 7200};
    unsigned fields = CP_SETUP_REPLY_STREAM_ID | CP_SETUP_REPLY_CONNECTION_ID_PRESENT;
    assert(item_fields(&w, &data, fields, &v, &item) == 3 &&
           item_value(&v, item, "streamID") == 1 &&
           !bp_dict(&v, item, "streamConnectionID", &object));
    data.connection_id_present = 1;
    assert(item_fields(&w, &data, fields, &v, &item) == 4 &&
           item_value(&v, item, "streamConnectionID") == 11);
}
int main(void) {
    test_ids();
    test_teardown_lanes();
    test_reply_item();
    return 0;
}
