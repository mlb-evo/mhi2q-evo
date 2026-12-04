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
static int next_ready;
static int road_ready;
static unsigned road_class;
void render_get_layout_matrix(float *matrix) {
    float mv[16];
    assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), cr_stock_original_units(), 328.f / 181,
                                    0, 0, 0, 0, matrix, mv));
    for (unsigned c = 0; c < 4; ++c) {
        matrix[4 * c + 1] -= .25f * matrix[4 * c + 3];
    }
}
int cr_stock_psf_provider_get(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *source,
                              uint64_t now, cr_stock_psf_scene_t *out) {
    (void)p;
    memset(out, 0, sizeof(*out));
    if (!source || !cr_nav_evidence_fresh(source, now)) {
        return 0;
    }
    unsigned index = source->maneuver_generation == 9;
    if (index && !next_ready) {
        return 0;
    }
    if (source->maneuver_generation != fixtures[index].maneuver_generation) {
        return 0;
    }
    *out = fixtures[index];
    return 1;
}
int cr_stock_psf_provider_road(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *source,
                               uint64_t now, cr_stock_road_style_t *out) {
    (void)p;
    memset(out, 0, sizeof(*out));
    if (road_ready && cr_nav_position_fresh(source, now)) {
        *out = (cr_stock_road_style_t){source->route_generation,
                                       source->maneuver_generation,
                                       source->fix.source_epoch,
                                       source->fix.observed_ms,
                                       1,
                                       road_class};
    }
    return out->valid;
}
static void start_case(const maneuver_state_t *state) {
    memset(&g_engine, 0, sizeof(g_engine));
    g_engine.current = *state;
    g_engine.current_scene = cr_scene_create();
    g_engine.next_scene = cr_scene_create();
    assert(g_engine.current_scene && g_engine.next_scene);
    cr_nav_snapshot_t source = {0};
    source.route_generation = 7;
    source.maneuver_generation = 8;
    source.flags = CR_NAV_FLAGS_ALL;
    source.distance_ms = fixture_ms;
    source.distance_m = 30;
    source.fix = (struct cp_nav_fix){1, fixture_ms, 569499905, 241002608, 330642, 10000, 1};
    source.maneuver = *state;
    cr_nav_context_assign(&g_engine.current_navigation, 7, 8);
    cr_nav_context_observe(&g_engine.current_navigation, &source, fixture_ms);
    g_nav_snapshot.owner_route = 7;
    g_nav_snapshot.owner_maneuver = 8;
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->kind == CR_SCENE_PSF);
    cr_cmd_t command = {0};
    command.cmd = CMD_MANEUVER;
    navigation_command(&command);
    g_nav_snapshot.owner_route = 7;
    g_nav_snapshot.owner_maneuver = 9;
    engine_apply_maneuver(state);
    assert(g_engine.phase == ENGINE_MATCHING);
    source.maneuver_generation = 9;
    cr_nav_context_observe(&g_engine.next_navigation, &source, fixture_ms);
}
static void finish_case(void) {
    cr_scene_destroy(g_engine.current_scene);
    cr_scene_destroy(g_engine.next_scene);
}
static void both_carplay(void) {
    assert(!g_engine.map_transition);
    assert(cr_scene_info(g_engine.current_scene)->kind == CR_SCENE_ROAD);
    assert(cr_scene_info(g_engine.next_scene)->kind == CR_SCENE_ROAD);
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
    next_ready = 0;
    start_case(&g.maneuver);
    prepare_engine_scenes();
    assert(g_engine.phase == ENGINE_MATCHING);
    fixture_ms += 50;
    next_ready = 1;
    prepare_engine_scenes();
    assert(g_engine.phase == ENGINE_PUSHING && g_engine.map_transition);
    assert(cr_scene_info(g_engine.current_scene)->kind == CR_SCENE_PSF &&
           cr_scene_info(g_engine.next_scene)->kind == CR_SCENE_PSF);
    ++fixtures[1].key;
    prepare_engine_scenes();
    both_carplay();
    --fixtures[1].key;
    prepare_engine_scenes();
    both_carplay();
    finish_case();
    /* No late result may switch a transition already started with CarPlay. */
    next_ready = 0;
    start_case(&g.maneuver);
    fixture_ms += 101;
    prepare_engine_scenes();
    assert(g_engine.phase == ENGINE_PUSHING);
    both_carplay();
    next_ready = 1;
    prepare_engine_scenes();
    both_carplay();
    finish_case();
    /* A real native build failure declines the complete pair before paint. */
    start_case(&g.maneuver);
    fixtures[1].roads[0].axis.points[0].x = NAN;
    prepare_engine_scenes();
    both_carplay();
    fixtures[1] = fixtures[0];
    fixtures[1].maneuver_generation = 9;
    finish_case();
    start_case(&g.maneuver);
    g_engine.next_navigation.evidence.fix.source_epoch = 2;
    prepare_engine_scenes();
    both_carplay();
    finish_case();
    /* Current-road width has its own lease even with expired distance and no angles. */
    memset(&g_engine, 0, sizeof(g_engine));
    g_engine.current_scene = cr_scene_create();
    g_engine.next_scene = cr_scene_create();
    assert(g_engine.current_scene && g_engine.next_scene);
    g_engine.current.icon = ICON_APPROACH;
    cr_nav_snapshot_t straight = {0};
    straight.route_generation = 7;
    straight.maneuver_generation = 8;
    straight.flags = CR_NAV_ACTIVE;
    straight.distance_m = 40;
    straight.distance_ms = fixture_ms - CP_NAV_FRESH_MS - 1;
    straight.fix = (struct cp_nav_fix){1, fixture_ms, 569499905, 241002608, 330642, 10000, 1};
    straight.maneuver = g_engine.current;
    cr_nav_context_assign(&g_engine.current_navigation, 7, 8);
    cr_nav_context_observe(&g_engine.current_navigation, &straight, fixture_ms);
    g_nav_snapshot.owner_route = 7;
    g_nav_snapshot.owner_maneuver = 8;
    road_ready = 1;
    road_class = 0;
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->road_class_verified);
    assert(cr_scene_info(g_engine.current_scene)->road_class == 0);
    g_nav_snapshot.owner_maneuver = 9;
    engine_apply_maneuver(&straight.maneuver);
    assert(g_engine.phase == ENGINE_PUSHING);
    straight.maneuver_generation = 9;
    cr_nav_context_observe(&g_engine.next_navigation, &straight, fixture_ms);
    road_class = 1;
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->road_class == 0);
    assert(cr_scene_info(g_engine.next_scene)->road_class == 1);
    /* A late class change must not resize either scene mid-push. */
    road_class = 3;
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->road_class == 0);
    assert(cr_scene_info(g_engine.next_scene)->road_class == 1);
    fixture_ms += CP_NAV_FRESH_MS + 1;
    prepare_engine_scenes();
    assert(!cr_scene_info(g_engine.current_scene)->road_class_verified);
    assert(!cr_scene_info(g_engine.next_scene)->road_class_verified);
    straight.fix.observed_ms = fixture_ms;
    cr_nav_context_observe(&g_engine.next_navigation, &straight, fixture_ms);
    prepare_engine_scenes();
    assert(!cr_scene_info(g_engine.next_scene)->road_class_verified); // No late reactivation.
    g_engine.phase = ENGINE_IDLE;
    straight.maneuver_generation = 8;
    g_nav_snapshot.owner_maneuver = 8;
    cr_nav_context_observe(&g_engine.current_navigation, &straight, fixture_ms);
    prepare_engine_scenes();
    assert(cr_scene_info(g_engine.current_scene)->road_class_verified);
    assert(cr_scene_info(g_engine.current_scene)->road_class == 3);
    g_engine.phase = ENGINE_PUSHING;
    straight.fix.source_epoch++;
    cr_nav_context_observe(&g_engine.current_navigation, &straight, fixture_ms);
    prepare_engine_scenes();
    assert(!cr_scene_info(g_engine.current_scene)->road_class_verified);
    finish_case();
    cr_stock_psf_area_free(&area);
    cr_stock_psf_close(reader);
    cr_stock_original_shutdown();
    puts("PSF pair admission, bounded wait, late-result latch and atomic fallback passed");
    return 0;
}
