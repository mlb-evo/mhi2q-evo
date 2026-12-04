#include "../src/carplay_manager/iap2/iap2_application_router.h"
#include <assert.h>
#include <string.h>
/* Independent literal CSM vectors: "@@", total length, message ID, parameters. */
static const unsigned char pause_update[] = {'@', '@', 0, 15, 0x50, 0x01, 0, 9,
                                             0,   1,   0, 5,  0,    0,    2};
static const unsigned char bad_update[] = {'@', '@', 0, 10, 0x50, 0x01, 0, 3, 0, 0};
static const unsigned char power_update[] = {'@', '@', 0, 22, 0xae, 0x01, 0, 5, 0, 4, 0,
                                             0,   5,   0, 5,  1,    0,    6, 0, 6, 0, 100};
static const unsigned char lists_update[] = {0x40, 0x40, 0, 12, 0x41, 0x71, 0, 6, 0, 2, 0, 0};
static const unsigned char route_update[] = {'@', '@', 0, 6, 0x52, 0x02};
static const unsigned char library_update[] = {'@', '@', 0, 6, 0x4c, 0x04};
static const unsigned char unknown_update[] = {'@', '@', 0, 6, 0x12, 0x34};

struct capture {
    unsigned now_playing, phone, route, lists, fail;
    unsigned route_id;
    size_t route_size;
    enum iap2_phone_family family;
};
static int now_playing(void *context, const struct iap2_now_playing_state *state) {
    struct capture *c = context;
    assert(state->playback.status == 2);
    ++c->now_playing;
    return !c->fail;
}
static int phone(void *context, const struct iap2_phone_state *state,
                 enum iap2_phone_family family) {
    struct capture *c = context;
    assert(state->power.level == 100 && state->power.charging == 1);
    ++c->phone;
    c->family = family;
    return !c->fail;
}
static void route(void *context, unsigned id, const unsigned char *message, size_t size) {
    struct capture *c = context;
    assert(message == route_update);
    ++c->route;
    c->route_id = id;
    c->route_size = size;
}
static void lists(void *context, const unsigned char *payload, size_t size) {
    struct capture *c = context;
    assert(payload == lists_update + 6 && size == 6);
    ++c->lists;
}
static struct iap2_app_result route_message(struct iap2_app_router *r, struct capture *c,
                                            int admitted, const unsigned char *m, size_t n) {
    const struct iap2_app_sinks sinks = {c, now_playing, phone, route, lists};
    return iap2_app_route(r, &sinks, admitted, m, n);
}
int main(void) {
    struct iap2_app_router r;
    struct capture c;
    struct iap2_app_result result;
    memset(&c, 0, sizeof(c));
    iap2_app_router_reset(&r);

    result = route_message(&r, &c, 1, pause_update, sizeof(pause_update));
    assert(result.kind == IAP2_APP_NOW_PLAYING && result.status == IAP2_APP_APPLIED);
    assert(result.id == 0x5001 && c.now_playing == 1 && r.now_playing.playback.status == 2);
    result = route_message(&r, &c, 1, bad_update, sizeof(bad_update));
    assert(result.kind == IAP2_APP_NOW_PLAYING && result.status == IAP2_APP_REJECTED);
    assert(c.now_playing == 1);
    /* Unadmitted updates are never decoded into the retained state. */
    iap2_app_router_reset(&r);
    result = route_message(&r, &c, 0, pause_update, sizeof(pause_update));
    assert(result.status == IAP2_APP_REJECTED && !r.now_playing.revisions[1] && c.now_playing == 1);
    c.fail = 1;
    result = route_message(&r, &c, 1, pause_update, sizeof(pause_update));
    assert(result.status == IAP2_APP_SINK_FAILED && c.now_playing == 2);
    c.fail = 0;

    result = route_message(&r, &c, 1, power_update, sizeof(power_update));
    assert(result.kind == IAP2_APP_PHONE && result.status == IAP2_APP_APPLIED);
    assert(result.family == IAP2_PHONE_POWER && c.family == IAP2_PHONE_POWER && c.phone == 1);
    result = route_message(&r, &c, 0, power_update, sizeof(power_update));
    assert(result.kind == IAP2_APP_PHONE && result.status == IAP2_APP_REJECTED && c.phone == 1);

    result = route_message(&r, &c, 0, route_update, sizeof(route_update));
    assert(result.kind == IAP2_APP_ROUTE_GUIDANCE && result.status == IAP2_APP_IGNORED);
    assert(!c.route);
    result = route_message(&r, &c, 1, route_update, sizeof(route_update));
    assert(result.status == IAP2_APP_APPLIED && c.route == 1);
    assert(c.route_id == 0x5202 && c.route_size == sizeof(route_update));

    result = route_message(&r, &c, 0, lists_update, sizeof(lists_update));
    assert(result.kind == IAP2_APP_PHONE_LISTS && result.status == IAP2_APP_IGNORED && !c.lists);
    result = route_message(&r, &c, 1, lists_update, sizeof(lists_update));
    assert(result.kind == IAP2_APP_PHONE_LISTS && result.status == IAP2_APP_APPLIED &&
           c.lists == 1 && c.route == 1);

    result = route_message(&r, &c, 0, library_update, sizeof(library_update));
    assert(result.kind == IAP2_APP_STUB && result.status == IAP2_APP_IGNORED && !result.first);
    result = route_message(&r, &c, 1, library_update, sizeof(library_update));
    assert(result.kind == IAP2_APP_STUB && result.first);
    result = route_message(&r, &c, 1, library_update, sizeof(library_update));
    assert(result.kind == IAP2_APP_STUB && !result.first && r.stub_seen);

    result = route_message(&r, &c, 1, unknown_update, sizeof(unknown_update));
    assert(result.kind == IAP2_APP_UNHANDLED && result.id == 0x1234);
    result = route_message(&r, &c, 1, unknown_update, 5);
    assert(result.kind == IAP2_APP_UNHANDLED && !result.id);
    iap2_app_router_reset(&r);
    assert(!r.stub_seen && !r.phone.power.level);

    assert(iap2_app_vehicle_reply_superseded(0xa100, 0xa101));
    assert(iap2_app_vehicle_reply_superseded(0xa102, 0xa101));
    assert(iap2_app_vehicle_reply_superseded(0xfffa, 0xfffb));
    assert(iap2_app_vehicle_reply_superseded(0xfffc, 0xfffb));
    assert(!iap2_app_vehicle_reply_superseded(0xa100, 0xfffb));
    assert(!iap2_app_vehicle_reply_superseded(0xfffa, 0xa101));
    assert(!iap2_app_vehicle_reply_superseded(0x5001, 0));
    return 0;
}
