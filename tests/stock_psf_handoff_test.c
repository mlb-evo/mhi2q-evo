/* Production engine control + actual retained scenes, fixed acquisition clock.
 * Only async-result availability and frame time are controlled by the fixture. */
#include <time.h>

static unsigned long fixture_ms = 10000;
static int handoff_clock(clockid_t id, struct timespec *out) {
    (void)id;
    out->tv_sec = fixture_ms / 1000;
    out->tv_nsec = (fixture_ms % 1000) * 1000000;
    return 0;
}
#define clock_gettime handoff_clock
#define main unused_renderer_main
#include "../src/maneuver_render/main.c"
#undef main
#undef clock_gettime
#include "../src/maneuver_render/stock_original.h"
#include "../src/maneuver_render/stock_kdk_camera.h"
#include <assert.h>
static cr_stock_psf_scene_t fixtures[2];
void render_get_layout_matrix(float *matrix) {
    float mv[16];
    assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), cr_stock_original_units(), 328.f / 181,
                                    0, 0, 0, 0, matrix, mv));
    for (unsigned c = 0; c < 4; ++c) {
        matrix[4 * c + 1] -= .25f * matrix[4 * c + 3];
    }
}
static void word(unsigned char *p, uint32_t v) {
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
static void deliver_route(const cr_stock_psf_scene_t *map, uint64_t route, uint64_t owner,
                          unsigned style) {
    static unsigned token;
    static cp_scene_decision_t decision;
    static unsigned char bytes[CP_SCENE_MAX_BYTES];
    memset(&decision, 0, sizeof(decision));
    decision.route = owner ? route : 0;
    decision.maneuver = owner;
    decision.active = owner != 0;
    decision.view = owner ? CP_VIEW_KDK : CP_VIEW_NONE;
    decision.available_views = owner ? 1u << CP_VIEW_KDK : 0;
    decision.lanes.event_index = (int32_t)owner;
    decision.lanes.count = owner ? 1 : 0;
    decision.lanes.showing = decision.lanes.complete = owner != 0;
    decision.lanes.lanes[0].status = 2;
    if (map) {
        decision.map = *map;
    }
    if (style) {
        decision.style = (cr_stock_road_style_t){7, owner, 1, fixture_ms, 1, style - 1};
    }
    size_t size = cp_scene_encode(&decision, bytes, sizeof(bytes));
    assert(size);
    cr_cmd_t c = {0};
    c.cmd = CMD_SCENE_BEGIN;
    word(c.payload, ++token);
    word(c.payload + 4, (uint32_t)size);
    assert(navigation_command(&c));
    for (size_t at = 0; at < size; at += CP_SCENE_CHUNK_BYTES) {
        memset(&c, 0, sizeof(c));
        c.cmd = CMD_SCENE_DATA;
        word(c.payload, token);
        word(c.payload + 4, (uint32_t)at);
        size_t n = size - at < CP_SCENE_CHUNK_BYTES ? size - at : CP_SCENE_CHUNK_BYTES;
        memcpy(c.payload + 8, bytes + at, n);
        assert(navigation_command(&c));
    }
    c.cmd = CMD_SCENE_COMMIT;
    assert(navigation_command(&c));
    assert(g_scene_decoder.ready);
    engine_update_decisions();
}
static void deliver(const cr_stock_psf_scene_t *map, uint64_t owner, unsigned style) {
    deliver_route(map, 7, owner, style);
}
static void start_case(const maneuver_state_t *state) {
    memset(&g_engine, 0, sizeof(g_engine));
    memset(&g_scene_decoder, 0, sizeof(g_scene_decoder));
    g_engine.current = *state;
    g_engine.current_scene = cr_scene_create();
    g_engine.next_scene = cr_scene_create();
    assert(g_engine.current_scene && g_engine.next_scene);
    cr_nav_context_assign(&g_engine.current_navigation, 7, 8);
    g_nav_snapshot.owner_route = 7;
    g_nav_snapshot.owner_maneuver = 8;
    deliver(fixtures, 8, 0);
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->kind == CR_SCENE_PSF);
    g_nav_snapshot.owner_maneuver = 9;
    engine_apply_maneuver(state);
    assert(g_engine.phase == ENGINE_MATCHING);
}
static void finish_case(void) {
    cr_scene_destroy(g_engine.current_scene);
    cr_scene_destroy(g_engine.next_scene);
}
static void both(cr_scene_kind_t kind) {
    assert(cr_scene_info(g_engine.current_scene)->kind == kind);
    assert(cr_scene_info(g_engine.next_scene)->kind == kind);
}
int main(int argc, char **argv) {
    assert(argc == 2);
    cr_stock_psf_t *reader = cr_stock_psf_open(argv[1]);
    assert(reader);
    struct cp_nav_fix fix = {1, 10000, 569499905, 241002608, 330642, 10000, 1};
    cr_stock_psf_area_t area = {0};
    assert(cr_stock_psf_query(reader, &fix, 30, &area));
    cr_map_guidance_t g = {0};
    g.now_ms = g.fix_ms = g.distance_ms = 10000;
    g.active = g.has_exit_angle = g.has_junction_angles = g.fix_valid = 1;
    g.route_generation = 7;
    g.maneuver_generation = 8;
    g.course_deg = 330.642;
    g.speed_m_s = 10;
    g.distance_m = 30;
    g.maneuver.icon = ICON_TURN;
    g.maneuver.exit_angle = 3;
    g.maneuver.junction_angle_count = 1;
    g.maneuver.junction_angles[0] = 88;
    cr_map_match_t match = cr_map_match(&area.graph, &g);
    assert(match.reason == CR_MAP_MATCHED);
    cr_nav_snapshot_t source = {0};
    source.route_generation = 7;
    source.maneuver_generation = 8;
    source.maneuver = g.maneuver;
    assert(cr_stock_psf_scene_build(&area, &match, &source, fixtures));
    fixtures[1] = fixtures[0];
    fixtures[1].maneuver_generation = 9;
    start_case(&g.maneuver);
    prepare_engine_scenes();
    assert(g_engine.phase == ENGINE_MATCHING);
    fixture_ms += 50;
    deliver(fixtures + 1, 9, 0);
    prepare_engine_scenes();
    assert(g_engine.phase == ENGINE_PUSHING && g_engine.map_transition);
    both(CR_SCENE_PSF);
    assert(g_engine.current_navigation.lanes.event_index == 8);
    assert(g_engine.next_navigation.lanes.event_index == 9);
    assert(g_engine.current_navigation.view == CP_VIEW_KDK);
    uint64_t outgoing = g_engine.current_navigation.confirmed_map.key;
    fixture_ms += CP_NAV_FRESH_MS + 1;
    engine_update_decisions();
    prepare_engine_scenes();
    both(CR_SCENE_PSF);
    /* A later owner cannot replace the immutable outgoing animation scene. */
    cr_stock_psf_scene_t later = fixtures[1];
    later.maneuver_generation = 10;
    deliver(&later, 10, 0);
    prepare_engine_scenes();
    both(CR_SCENE_PSF);
    assert(g_engine.current_navigation.confirmed_map.key == outgoing);
    assert(g_engine.current_navigation.lanes.event_index == 8 &&
           g_engine.next_navigation.lanes.event_index == 9);
    /* Raw GPS/phone-evidence commands are retired and have no renderer authority. */
    cr_cmd_t raw = {0};
    raw.cmd = CMD_NAV_BEGIN;
    assert(navigation_command(&raw));
    prepare_engine_scenes();
    both(CR_SCENE_PSF);
    later.route_generation = 8;
    deliver_route(&later, 8, 10, 0);
    prepare_engine_scenes();
    both(CR_SCENE_ROAD);
    /* Explicit manager withdrawal revokes both copies, including a transition. */
    deliver(NULL, 0, 0);
    prepare_engine_scenes();
    both(CR_SCENE_ROAD);
    finish_case();
    /* A late manager result cannot switch geometry halfway through a phone push. */
    start_case(&g.maneuver);
    deliver(NULL, 9, 0);
    fixture_ms += 101;
    prepare_engine_scenes();
    assert(g_engine.phase == ENGINE_PUSHING && !g_engine.map_transition);
    both(CR_SCENE_ROAD);
    deliver(fixtures + 1, 9, 0);
    prepare_engine_scenes();
    both(CR_SCENE_ROAD);
    finish_case();
    /* Road style is a manager-owned decision, not a renderer GPS lease. */
    maneuver_state_t straight = {0};
    straight.icon = ICON_APPROACH;
    memset(&g_engine, 0, sizeof(g_engine));
    memset(&g_scene_decoder, 0, sizeof(g_scene_decoder));
    g_engine.current = straight;
    g_engine.current_scene = cr_scene_create();
    g_engine.next_scene = cr_scene_create();
    cr_nav_context_assign(&g_engine.current_navigation, 7, 8);
    g_nav_snapshot.owner_route = 7;
    g_nav_snapshot.owner_maneuver = 8;
    deliver(NULL, 8, 1);
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->road_class_verified &&
           cr_scene_info(g_engine.current_scene)->road_class == 0);
    fixture_ms += CP_NAV_FRESH_MS + 1;
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->road_class_verified);
    deliver(NULL, 0, 0);
    prepare_engine_scenes();
    assert(!cr_scene_info(g_engine.current_scene)->road_class_verified);
    finish_case();
    cr_stock_psf_area_free(&area);
    cr_stock_psf_close(reader);
    cr_stock_original_shutdown();
    puts("Manager-to-renderer scenes: actual PSF, atomic handoff, late result, withdrawal and "
         "immutable style passed");
    return 0;
}
