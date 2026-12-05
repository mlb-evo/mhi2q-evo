/* Route guidance: literal iAP2 vectors -> Java CarplayBus text, and the CPHB client. */
#include "../src/carplay_manager/route_guidance/carplay_rgd.h"
#include "../src/carplay_manager/route_guidance/rgd_state.h"
#include "../src/common/carplay_bus_protocol.h"

#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static char last[RGD_TEXT_CAPACITY_BYTES + 1];
static unsigned publishes;
static void capture(void *context, const char *text, size_t n) {
    (void)context;
    assert(n < sizeof(last));
    memcpy(last, text, n);
    last[n] = 0;
    ++publishes;
}
/* carplay_rgd output: sticky RGI text, sticky binary scene, alive signal. */
static unsigned scenes, alives, scene_after_text;
static uint32_t scene_sequence, alive_sequence;
static uint32_t sequence_of(const unsigned char *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void capture_route(void *context, unsigned type, const void *payload, size_t n) {
    static unsigned last_text;
    if (type == CPHB_EVT_RGD_UPDATE) {
        capture(context, payload, n);
        last_text = publishes;
    } else if (type == CPHB_EVT_GUIDANCE_SCENE) {
        assert(n > CPHB_GUIDANCE_SCENE_OFFSET);
        scene_sequence = sequence_of(payload);
        assert(scene_sequence);
        scene_after_text = last_text == publishes;
        ++scenes;
    } else {
        assert(type == CPHB_EVT_GUIDANCE_ALIVE && n == CPHB_GUIDANCE_ALIVE_BYTES);
        alive_sequence = sequence_of(payload);
        ++alives;
    }
}
static int has(const char *line) {
    char needle[256];
    snprintf(needle, sizeof(needle), "\n%s\n", line);
    return strstr(last, needle) != NULL;
}

/* Builds "@@" len id + TLVs from (tag, bytes, n) triples. */
static size_t csm(unsigned char *out, unsigned id, const unsigned char *tlvs, size_t n) {
    out[0] = out[1] = '@';
    out[2] = (unsigned char)((n + 6) >> 8);
    out[3] = (unsigned char)(n + 6);
    out[4] = (unsigned char)(id >> 8);
    out[5] = (unsigned char)id;
    memcpy(out + 6, tlvs, n);
    return n + 6;
}

static void feed(struct rgd_state *s, unsigned id, const unsigned char *tlvs, size_t n,
                 uint64_t now) {
    unsigned char m[512];
    assert(rgd_state_receive(s, id, m, csm(m, id, tlvs, n), now));
}

/* Independent literal TLVs (big-endian len incl. 4-byte header, tag, value). */
static const unsigned char route_set[] = {
    0, 5, 0, 1,    1,                                             /* RouteGuidanceState=ROUTE_SET */
    0, 8, 0, 7,    0,   0,   0x30, 0x39,                          /* DistanceRemaining=12345 */
    0, 9, 0, 3,    'M', 'a', 'i',  'n',  '\n',                    /* CurrentRoad "Main\n" */
    0, 8, 0, 0x0d, 0,   7,   0,    8,                             /* ManeuverList 7,8 */
    0, 6, 0, 0x0e, 0,   2,                                        /* ManeuverCount=2 */
    0, 5, 0, 0x0f, 0,                                             /* shown in app = 0 */
    0, 6, 0, 0x10, 0,   3,                                        /* LaneGuidanceIndex=3 */
    0, 5, 0, 0x15, 9};                                            /* iOS 17 key: ignored */
static const unsigned char maneuver7[] = {0, 6, 0, 1,    0,    7, /* index 7 */
                                          0, 5, 0, 3,    2,       /* RIGHT_TURN */
                                          0, 6, 0, 0x0b, 0,    90,       /* exit angle 90 */
                                          0, 6, 0, 0x0a, 0xff, 0xa6,     /* junction angle -90 */
                                          0, 6, 0, 0x0a, 0,    45,       /* junction angle 45 */
                                          0, 7, 0, 2,    'G',  'o',  0}; /* description */
static const unsigned char maneuver8[] = {0, 6, 0, 1,    0, 8,
                                          0, 5, 0, 3,    1, /* index 8, LEFT_TURN, no exit angle */
                                          0, 6, 0, 0x0c, 0, 3}; /* linked lane guidance 3 */
static const unsigned char lanes3[] = {0, 6,  0, 1, 0, 3,       /* lane guidance index 3 */
                                       0, 27, 0, 2,             /* LaneInformation group */
                                       0, 6,  0, 0, 0, 0,       /*   position 0 */
                                       0, 5,  0, 1, 2,          /*   status PREFERRED */
                                       0, 6,  0, 2, 0, 20,      /*   angle 20 */
                                       0, 6,  0, 3, 0, 40};     /*   highlight 40 */

static void state_vectors(void) {
    struct rgd_state *s = malloc(sizeof(*s));
    char line[64];
    rgd_state_init(s, capture, NULL);
    rgd_state_clear(s, "init");
    unsigned long long generation = s->route_generation;
    snprintf(line, sizeof(line), "@routeguidance\nroute_generation:n:%llu\n", generation);
    assert(!strncmp(last, line, strlen(line)) && has("route_state:n:0") &&
           has("maneuver_count:n:0") && has("disconnect_reason:s:init"));
    /* A maneuver before any update is rejected (MHI3 ordering). */
    unsigned before = publishes;
    feed(s, 0x5202, maneuver7, sizeof(maneuver7), 10);
    assert(publishes == before);

    /* The new list reserves slots at once; distance is an explicit unknown. */
    feed(s, 0x5201, route_set, sizeof(route_set), 20);
    assert(has("route_state:n:1") && has("dist_dest_m:n:12345") && has("current_road:s:Main / ") &&
           has("maneuver_count:n:2") && has("visible_in_app:n:0") &&
           has("lane_guidance_index:n:3") && has("maneuver_list:s:0,1") &&
           has("dist_maneuver_m:n:-1") && has("m0_full:n:1") && has("m0_ver:n:2") &&
           has("m1_full:n:1") && has("m1_ver:n:3") && !strstr(last, "m0_type") &&
           !strstr(last, "lane_guidance_slot") && !strstr(last, "lane_guidance_total"));
    assert(s->unknown_tlvs == 0);

    feed(s, 0x5202, maneuver7, sizeof(maneuver7), 30);
    assert(has("maneuver_list:s:0,1") && has("m0_type:n:2") && has("m0_turn_angle:n:90") &&
           has("m0_exit_angle:n:90") && has("m0_junction_angles:s:-90,45") && has("m0_name:s:Go") &&
           has("m0_ver:n:2"));
    feed(s, 0x5202, maneuver8, sizeof(maneuver8), 40);
    assert(has("m1_type:n:1") && has("m1_full:n:1") && !strstr(last, "m1_exit_angle:") &&
           !strstr(last, "m1_turn_angle:") && !strstr(last, "linked_lane") &&
           !strstr(last, "m1_lane_count"));

    feed(s, 0x5204, lanes3, sizeof(lanes3), 50);
    assert(has("lg0_index:n:3") && has("lg0_lane_count:n:1") && has("lg0_lane_complete:n:1") &&
           has("lg0_lane_positions:s:0") && has("lg0_lane_directions:s:40") &&
           has("lg0_lane_status:s:2") && has("lg0_lane_angles:s:20") && has("lg1_index:n:-1") &&
           has("lg1_lane_complete:n:0"));
    /* A 0x5201 that moves the current lane event drops passed events. */
    static const unsigned char lane_next[] = {0, 6, 0, 0x10, 0, 5};
    feed(s, 0x5201, lane_next, sizeof(lane_next), 60);
    assert(has("lane_guidance_index:n:5") && has("lg0_index:n:-1"));

    /* Non-reroute route_state=0 is held, then released after the grace. */
    static const unsigned char zero[] = {0, 5, 0, 1, 0};
    before = publishes;
    feed(s, 0x5201, zero, sizeof(zero), 100);
    rgd_state_tick(s, 100 + RGD_ROUTE_ZERO_GRACE_MS - 1);
    assert(publishes == before);
    rgd_state_tick(s, 100 + RGD_ROUTE_ZERO_GRACE_MS);
    assert(publishes == before + 1 &&
           !strcmp(last, "@routeguidance\nroute_state:n:0\nmaneuver_count:n:0\n"));
    assert(s->route_generation > generation);

    /* A reroute reset never times out and active evidence cancels it. */
    static const unsigned char reroute[] = {0, 5, 0, 1, 5};
    feed(s, 0x5201, route_set, sizeof(route_set), 2000);
    feed(s, 0x5201, reroute, sizeof(reroute), 2010);
    before = publishes;
    feed(s, 0x5201, zero, sizeof(zero), 2020);
    rgd_state_tick(s, 100000);
    assert(publishes == before);
    feed(s, 0x5201, route_set, sizeof(route_set), 100010);
    assert(publishes == before + 1 && has("route_state:n:1"));

    /* source_supports_rg=0 with state 0 is an immediate hard clear. */
    static const unsigned char hard[] = {0, 5, 0, 1, 0, 0, 5, 0, 0x14, 0};
    feed(s, 0x5201, hard, sizeof(hard), 100020);
    assert(has("route_state:n:0") && has("source_supports_rg:n:0") && !strstr(last, "m0_"));

    /* Malformed framing rejects the whole delta: nothing is published. */
    static const unsigned char broken[] = {0, 40, 0, 1, 1};
    before = publishes;
    feed(s, 0x5201, broken, sizeof(broken), 100030);
    assert(s->rejected_messages == 1 && publishes == before);
    /* A lane without status is not a complete snapshot. */
    static const unsigned char partial[] = {0, 6, 0, 1, 0, 9, 0, 10, 0, 2, 0, 6, 0, 0, 0, 1};
    feed(s, 0x5204, partial, sizeof(partial), 100040);
    assert(has("lg0_index:n:9") && has("lg0_lane_complete:n:0"));
    free(s);
}

static void navigation_vectors(void) {
    struct rgd_state *s = malloc(sizeof(*s));
    rgd_state_init(s, capture, NULL);
    rgd_state_clear(s, "nav_test");
    struct cp_nav_fix fix = {7, 9000, 481173000, 115166667, 84400, 11524, 1};
    unsigned before = publishes;
    rgd_state_position(s, &fix, 9000);
    assert(publishes == before);
    feed(s, 0x5201, route_set, sizeof(route_set), 9000);
    assert(has("nav_fix_valid:n:1") && has("nav_fix_at:n:9000") && has("nav_lat_e7:n:481173000"));
    const unsigned char distance[] = {0, 8, 0, 0x0a, 0, 0, 0, 40};
    feed(s, 0x5201, distance, sizeof(distance), 9100);
    assert(has("nav_distance_at:n:9100"));
    before = publishes;
    rgd_state_position(s, &fix, 9500);
    assert(publishes == before);
    rgd_state_position(s, &fix, 11001);
    assert(has("nav_fix_valid:n:0") && has("nav_distance_at:n:9100"));
    fix.observed_ms = 11000;
    rgd_state_position(s, &fix, 11001);
    assert(has("nav_fix_at:n:11000") && has("nav_distance_at:n:9100"));
    const unsigned char next[] = {0, 6, 0, 0x0d, 0, 8};
    feed(s, 0x5201, next, sizeof(next), 11100);
    assert(has("nav_distance_at:n:0"));
    feed(s, 0x5201, distance, sizeof(distance), 11200);
    assert(has("nav_distance_at:n:11200"));
    rgd_state_position(s, NULL, 11201);
    assert(has("nav_fix_valid:n:0"));
    const unsigned char zero[] = {0, 5, 0, 1, 0};
    feed(s, 0x5201, zero, sizeof(zero), 12000);
    before = publishes;
    fix.observed_ms = 12001;
    rgd_state_position(s, &fix, 12001);
    assert(publishes == before);
    rgd_state_clear(s, "disconnect");
    assert(has("nav_fix_valid:n:0") && has("nav_distance_at:n:0"));
    free(s);
}

/* Literal phone bytes distinguish omission, explicit zero, signed angles,
 * explicit 1000 and a short unusable TLV. No generated parser round trip. */
static void angle_presence_vectors(void) {
    static const unsigned char zero[] = {0, 6, 0, 1, 0, 7, 0, 5, 0, 3, 2, 0, 6, 0, 0x0b, 0, 0};
    static const unsigned char negative[] = {0, 6, 0, 1, 0, 7,    0,    5,   0,
                                             3, 1, 0, 6, 0, 0x0b, 0xff, 0xa6};
    static const unsigned char sentinel[] = {0, 6, 0, 1, 0, 7,    0, 5,   0,
                                             3, 2, 0, 6, 0, 0x0b, 3, 0xe8};
    static const unsigned char absent[] = {0, 6, 0, 1, 0, 7, 0, 5, 0, 3, 2};
    static const unsigned char short_angle[] = {0, 6, 0, 1, 0, 7, 0, 5, 0, 3, 2, 0, 5, 0, 0x0b, 0};
    const unsigned char *vectors[] = {zero, negative, sentinel, absent, short_angle};
    const size_t sizes[] = {sizeof(zero), sizeof(negative), sizeof(sentinel), sizeof(absent),
                            sizeof(short_angle)};
    const int values[] = {0, -90, 1000};
    struct rgd_state *s = malloc(sizeof(*s));
    assert(s);
    rgd_state_init(s, capture, NULL);
    feed(s, 0x5201, route_set, sizeof(route_set), 20);
    for (unsigned i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        unsigned char bytes[128];
        struct rgd_maneuver decoded;
        size_t n = csm(bytes, 0x5202, vectors[i], sizes[i]);
        assert(rgd_parse_maneuver(bytes, n, &decoded) == 0);
        assert(!!(decoded.present & RGD_MAN_EXIT_ANGLE) == (i < 3));
        feed(s, 0x5202, vectors[i], sizes[i], 30 + i);
        assert(has("m0_full:n:1") && has("m0_ver:n:2"));
        if (i < 3) {
            char line[64];
            assert(decoded.exit_angle == values[i]);
            snprintf(line, sizeof(line), "m0_exit_angle:n:%d", values[i]);
            assert(has(line));
            snprintf(line, sizeof(line), "m0_turn_angle:n:%d", values[i]);
            assert(has(line));
        } else {
            assert(!strstr(last, "m0_exit_angle:") && !strstr(last, "m0_turn_angle:"));
        }
    }
    free(s);
}

/* This executable deliberately links no cluster bus or telephony source. */
static void owner_vectors(void) {
    assert(!carplay_rgd_start(NULL, NULL));
    struct carplay_rgd *r = carplay_rgd_start(capture_route, NULL);
    assert(r && has("route_state:n:0"));
    /* The scene follows its RGI text in a separate frame, never inside it. */
    assert(scenes == 1 && scene_after_text && !strstr(last, "guidance_scene"));
    unsigned idle_publishes = publishes, idle_scenes = scenes;
    carplay_rgd_tick(r, 1000000, NULL);
    carplay_rgd_tick(r, 1005000, NULL);
    /* Idle heartbeat must not replay teardown, an unchanged scene or liveness. */
    assert(publishes == idle_publishes && scenes == idle_scenes && !alives);
    carplay_rgd_begin(r);
    assert(has("disconnect_reason:s:session_start"));
    unsigned char message[256];
    size_t n = csm(message, 0x5201, route_set, sizeof(route_set));
    carplay_rgd_receive(r, 0x5201, message, n, 100);
    n = csm(message, 0x5202, maneuver7, sizeof(maneuver7));
    carplay_rgd_receive(r, 0x5202, message, n, 100);
    /* An active scene is sent once per change, then only confirmed. */
    unsigned active_scenes = scenes;
    uint32_t active_sequence = scene_sequence;
    assert(active_scenes > idle_scenes && scene_after_text && !alives);
    carplay_rgd_tick(r, 101, NULL);
    carplay_rgd_tick(r, 900, NULL);
    assert(scenes == active_scenes && !alives);
    carplay_rgd_tick(r, 1101, NULL);
    assert(scenes == active_scenes && alives == 1 && alive_sequence == active_sequence);
    carplay_rgd_tick(r, 1500, NULL);
    assert(alives == 1);
    carplay_rgd_tick(r, 2101, NULL);
    assert(alives == 2 && alive_sequence == active_sequence);
    carplay_rgd_reset(r, "owner_end");
    /* Teardown withdraws the scene with a new sequence. */
    assert(scenes == active_scenes + 1 && scene_sequence != active_sequence);
    assert(has("disconnect_reason:s:owner_end") && has("route_state:n:0"));
    idle_publishes = publishes;
    carplay_rgd_tick(r, 2000000, NULL);
    assert(publishes == idle_publishes);
    carplay_rgd_stop(r);
}

int main(void) {
    angle_presence_vectors();
    state_vectors();
    navigation_vectors();
    owner_vectors();
    puts("Route guidance: literal 0x5201/0x5202/0x5204 vectors, slot/lane remap, reset debounce, "
         "hard clear and isolated navigation owner passed");
    return 0;
}
