#include "../src/carplay_manager/session/command.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <string.h>
#include <unistd.h>
#include "fixtures/airplay-command.inc"
#include "fixtures/airplay-playback.inc"
struct fixture {
    char trace[32];
    unsigned used, accepted;
    int state;
};
static void mark(struct fixture *f, char c) {
    assert(f->used + 1 < sizeof(f->trace));
    f->trace[f->used++] = c;
    f->trace[f->used] = 0;
}
static void received(void *context, const struct bp_view *v, const unsigned char *type,
                     size_t size) {
    (void)v;
    (void)type;
    (void)size;
    mark(context, 'r');
}
static int text_input(void *context, int state) {
    struct fixture *f = context;
    mark(f, 't');
    f->state = state;
    return f->accepted;
}
static void modes(void *context, const struct dm_state *state) {
    assert(state->screen == 1 && state->audio == 0);
    mark(context, 'm');
}
static void bluetooth(void *context, const char *address) {
    assert(!strcmp(address, "AA:BB:CC:DD:EE:FF"));
    mark(context, 'd');
}
static const struct cp_command_policy policy = {received, bluetooth};
struct vector {
    const unsigned char *bytes;
    size_t size;
    unsigned status, accepted;
    const char *trace;
    int state;
};
#define VECTOR(name, status, accepted, trace, state)                                               \
    { command_##name, sizeof(command_##name), status, accepted, trace, state }
/* disableBluetooth with params.deviceID (independent literal plist). */
static const unsigned char bluetooth_address[] = {
    0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd2, 0x01, 0x02, 0x03, 0x04, 0x54, 0x74,
    0x79, 0x70, 0x65, 0x56, 0x70, 0x61, 0x72, 0x61, 0x6d, 0x73, 0x5f, 0x10, 0x10, 0x64, 0x69,
    0x73, 0x61, 0x62, 0x6c, 0x65, 0x42, 0x6c, 0x75, 0x65, 0x74, 0x6f, 0x6f, 0x74, 0x68, 0xd1,
    0x05, 0x06, 0x58, 0x64, 0x65, 0x76, 0x69, 0x63, 0x65, 0x49, 0x44, 0x5f, 0x10, 0x11, 0x41,
    0x41, 0x3a, 0x42, 0x42, 0x3a, 0x43, 0x43, 0x3a, 0x44, 0x44, 0x3a, 0x45, 0x45, 0x3a, 0x46,
    0x46, 0x08, 0x0d, 0x12, 0x19, 0x2c, 0x2f, 0x38, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c};
struct player_fixture {
    unsigned calls;
    uint64_t stream_id;
    enum ap_playback_message message;
};
static unsigned player_message(void *context, uint64_t stream_id,
                               const struct cp_playback_command *c) {
    struct player_fixture *f = context;
    ++f->calls;
    f->stream_id = stream_id;
    f->message = c->message;
    return 200;
}
/* Two layers: outer {params: {data}}, inner plist with a string type. */
static void test_playback(void) {
    struct cp_playback_command c;
    assert(cp_playback_command_parse(playback_info, sizeof(playback_info), &c) &&
           c.message == AP_PLAYBACK_MESSAGE_INFO && c.message_id_present && c.message_id == 5);
    assert(cp_playback_command_parse(playback_insert, sizeof(playback_insert), &c) &&
           c.message == AP_PLAYBACK_MESSAGE_INSERT_ITEM && !c.message_id_present);
    unsigned item, object;
    const unsigned char *uuid;
    size_t size;
    assert(bp_dict(&c.inner, c.inner.root, AP_PLAYBACK_FIELD_ITEM, &item) &&
           bp_dict(&c.inner, item, AP_PLAYBACK_FIELD_ITEM_UUID, &object) &&
           bp_bytes(&c.inner, object, BP_ASCII_STRING, &uuid, &size) && size == 36);
    /* An unknown type parses; a non-integer messageID is not correlation. */
    assert(cp_playback_command_parse(playback_future, sizeof(playback_future), &c) &&
           c.message == AP_PLAYBACK_MESSAGE_UNKNOWN && c.type_size == 11 && !c.message_id_present);
    const struct {
        const unsigned char *bytes;
        size_t size;
    } malformed[] = {{playback_no_params, sizeof(playback_no_params)},
                     {playback_text_data, sizeof(playback_text_data)},
                     {playback_inner_array, sizeof(playback_inner_array)},
                     {playback_inner_untyped, sizeof(playback_inner_untyped)},
                     {command_unknown, sizeof(command_unknown)},
                     {NULL, 0}};
    for (unsigned i = 0; i < sizeof(malformed) / sizeof(malformed[0]); ++i) {
        assert(!cp_playback_command_parse(malformed[i].bytes, malformed[i].size, &c));
        assert(cp_playback_command_dispatch(malformed[i].bytes, malformed[i].size, 3, NULL,
                                            "event") == 400);
    }
    /* No player on the unit: 503, never a false 200. */
    assert(cp_playback_command_dispatch(playback_info, sizeof(playback_info), 3, NULL, "event") ==
           503);
    struct player_fixture f = {0};
    const struct cp_playback_player player = {&f, player_message};
    assert(cp_playback_command_dispatch(playback_insert, sizeof(playback_insert), 4, &player,
                                        "control") == 200 &&
           f.calls == 1 && f.stream_id == 4 && f.message == AP_PLAYBACK_MESSAGE_INSERT_ITEM);
}
static void test_parameters(void) {
    struct bp_writer w;
    struct bp_view v;
    size_t n;
    bp_init(&w);
    unsigned items[] = {bp_bool(&w, 1), bp_bool(&w, 0), bp_real(&w, 1.25), bp_signed_int(&w, -7)};
    unsigned keys[] = {bp_text(&w, "options"), bp_text(&w, "url"), bp_text(&w, "blob"),
                       bp_text(&w, "sessionToken"), bp_text(&w, "bad\nsecret")};
    unsigned array = bp_array(&w, items, 4), k = bp_text(&w, "values");
    unsigned values[] = {bp_object(&w, &k, &array, 1), bp_text(&w, "https://secret.invalid"),
                         bp_data(&w, "secret", 6), bp_int(&w, 987654321), bp_int(&w, 123456789)};
    int root = bp_object(&w, keys, values, 5);
    assert(root >= 0 && bp_finish(&w, root, &n) && bp_open(&v, w.bytes, n));
    int fds[2];
    assert(pipe(fds) == 0 && !cp_log_start(fds[1], "params"));
    cp_playback_log_parameters(&v, v.root);
    bp_init(&w);
    k = bp_text(&w, "list");
    unsigned repeated[25];
    unsigned flag = bp_bool(&w, 1);
    for (unsigned i = 0; i < 25; i++) {
        repeated[i] = flag;
    }
    array = bp_array(&w, repeated, 25);
    root = bp_object(&w, &k, &array, 1);
    assert(root >= 0 && bp_finish(&w, root, &n) && bp_open(&v, w.bytes, n));
    cp_playback_log_parameters(&v, v.root);
    cp_log_stop();
    close(fds[1]);
    char log[8192] = {0};
    size_t used = 0;
    ssize_t got;
    while ((got = read(fds[0], log + used, sizeof(log) - 1 - used)) > 0) {
        used += (size_t)got;
    }
    close(fds[0]);
    assert(!got && used < sizeof(log) - 1);
    assert(strstr(log, "key=options type=dict") &&
           strstr(log, "parent=1 index=0 key=values type=array"));
    assert(strstr(log, "parent=6 index=0 key=[] type=bool size=0 value=true") &&
           strstr(log, "value=false") && strstr(log, "value=1.25") && strstr(log, "value=-7"));
    assert(strstr(log, "key=url type=string") && strstr(log, "key=blob type=data") &&
           strstr(log, "key=<redacted>") && !strstr(log, "secret") && !strstr(log, "https") &&
           !strstr(log, "987654321") && !strstr(log, "123456789"));
    assert(strstr(log, "playback_parameters truncated=1") && !strstr(log, "id=25 "));
}
int main(void) {
    test_parameters();
    assert(!cp_log_start(STDERR_FILENO, "session_command_test"));
    test_playback();
    static const unsigned char malformed[] = "bplist00bad";
    const struct vector vectors[] = {
        VECTOR(unknown, 200, 1, "r", -1),
        VECTOR(invalid_type, 200, 1, "", -1),
        VECTOR(text_on, 200, 1, "rt", 1),
        VECTOR(text_off, 200, 1, "rt", 0),
        VECTOR(text_narrow, 200, 1, "rt", 0),
        VECTOR(text_bool, 400, 1, "r", -1),
        VECTOR(text_on, 503, 0, "rt", 1),
        VECTOR(modes_valid, 200, 1, "rm", -1),
        VECTOR(modes_invalid, 200, 1, "r", -1),
        /* No device address: no handoff. */
        VECTOR(bluetooth, 200, 1, "r", -1),
        VECTOR(bluetooth_legacy, 200, 1, "r", -1),
        {bluetooth_address, sizeof(bluetooth_address), 200, 1, "rd", -1},
        {malformed, sizeof(malformed) - 1, 200, 1, "", -1}};
    for (unsigned i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        const struct vector *v = &vectors[i];
        struct fixture f = {{0}, 0, v->accepted, -1};
        const struct cp_hmi_platform hmi = {
            .context = &f, .modes = modes, .text_input = text_input};
        assert(cp_command_dispatch(v->bytes, v->size, &policy, &hmi, "event", &f) == v->status);
        assert(!strcmp(f.trace, v->trace) && f.state == v->state);
    }
    /* Without the native HMI text input is unavailable and modes are dropped. */
    struct fixture f = {{0}, 0, 1, -1};
    assert(cp_command_dispatch(command_text_on, sizeof(command_text_on), &policy, NULL, "control",
                               &f) == 503);
    assert(cp_command_dispatch(command_modes_valid, sizeof(command_modes_valid), &policy, NULL,
                               "control", &f) == 200 &&
           !strcmp(f.trace, "rr"));
    cp_log_stop();
    return 0;
}
