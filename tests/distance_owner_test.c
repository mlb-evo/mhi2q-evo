/* Exercise the production dispatch of distance to current/next/pending state.
 * Other renderer functions are discarded; no process, socket or GL is started. */
#include <time.h>
static unsigned long fixture_ms = 10000;
static int owner_clock_gettime(clockid_t id, struct timespec *out) {
    (void)id;
    out->tv_sec = fixture_ms / 1000;
    out->tv_nsec = (fixture_ms % 1000) * 1000000;
    return 0;
}
#define clock_gettime owner_clock_gettime
#define main cr_unused_renderer_main
#include "../src/maneuver_render/main.c"
#undef main
#undef clock_gettime
#include <assert.h>
/* Controlled draw/clock receivers; the engine state machine is production code. */
void maneuver_start_push(void) {}
uint32_t maneuver_handoff_duration_ms(void) {
    return 1500;
}
const cr_scene_info_t *cr_scene_info(const cr_scene_t *scene) {
    (void)scene;
    return NULL;
}
int maneuver_is_pushing(void) {
    return 0;
}
int maneuver_is_animating(void) {
    return 0;
}
void maneuver_commit_pushed_state(const maneuver_state_t *s) {
    (void)s;
}
void render_invalidate_masks(void) {}
int cp_log_puts(const char *line) {
    (void)line;
    return 0;
}
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 0;
}
/* CLEAR must cancel a partially visible scene before the next reveal. */
static float received_alpha;
void render_set_global_alpha(float alpha) {
    received_alpha = alpha;
}
void render_reset_content_offset(void) {}
void cr_lane_panel_clear(cr_lane_panel_t *panel) {
    (void)panel;
}
void maneuver_set_distance(cr_distance_t current, cr_distance_t next) {
    (void)current;
    (void)next;
}
void maneuver_set_slide(float value) {
    assert(value == 1);
}
int main(void) {
    cr_distance_t d = {75, 200};
    g_engine.has_next = g_engine.has_pending = 0;
    assert(engine_set_distance(d));
    assert(!engine_set_distance(d));
    assert(g_distance_current.remaining_m == 75 && g_distance_next.remaining_m == -1);
    g_engine.has_next = 1;
    d.remaining_m = 30;
    engine_set_distance(d);
    assert(g_distance_current.remaining_m == 75 && g_distance_next.remaining_m == 30);
    g_engine.has_pending = 1;
    d.remaining_m = 10;
    engine_set_distance(d);
    assert(g_distance_current.remaining_m == 75 && g_distance_next.remaining_m == 30 &&
           g_distance_pending.remaining_m == 10);
    g_engine.phase = ENGINE_PUSHING;
    engine_tick();
    assert(g_distance_current.remaining_m == 30 && g_distance_next.remaining_m == 10);
    assert(g_engine.has_next && !g_engine.has_pending && g_engine.phase == ENGINE_PUSHING);
    engine_tick();
    assert(g_distance_current.remaining_m == 10 && !g_engine.has_next);
    cr_stock_reveal_begin(&g_reveal, 1000, 300);
    cr_stock_reveal_tick(&g_reveal, 1150);
    assert(g_reveal.active && g_reveal.alpha == .5f);
    clear_maneuver();
    assert(g_cleared && g_reveal.alpha == 0 && !g_reveal.active && received_alpha == 0);
    assert(!g_engine.has_next && !g_engine.has_pending && g_engine.phase == ENGINE_IDLE);
    assert(g_distance_current.remaining_m == -1 && g_distance_next.remaining_m == -1 &&
           g_distance_pending.remaining_m == -1);
    assert(!cr_stock_reveal_tick(&g_reveal, 2000) && g_reveal.alpha == 0);
    /* Exercise the production navigation dispatch, including the fragmented
     * MANEUVER/PROGRESS barrier. Independent legacy progress cannot rebind it. */
    g_nav_snapshot.ready = 1;
    g_nav_snapshot.owner_route = 999;
    cr_cmd_t man = {0}, progress = {0}, complete = {0};
    man.cmd = CMD_MANEUVER;
    man.flags = CR_DISTANCE_FLAG;
    progress.cmd = CMD_PROGRESS;
    progress.flags = CR_DISTANCE_FLAG | CR_NAV_OWNER_FLAG;
    const uint8_t route[8] = {0, 0, 0, 0, 0, 0, 0, 7}, maneuver[8] = {0, 0, 0, 0, 0, 0, 0, 8};
    memcpy(progress.payload + CR_NAV_OWNER_ROUTE_OFFSET, route, sizeof(route));
    memcpy(progress.payload + CR_NAV_OWNER_MANEUVER_OFFSET, maneuver, sizeof(maneuver));
    assert(!navigation_command(&man) && !g_nav_snapshot.ready && !g_nav_snapshot.owner_route);
    assert(!cr_distance_snapshot_feed(&g_distance_snapshot, &man, &complete));
    assert(!navigation_command(&progress) && g_nav_snapshot.owner_route == 7 &&
           g_nav_snapshot.owner_maneuver == 8);
    assert(cr_distance_snapshot_feed(&g_distance_snapshot, &progress, &complete));
    progress.payload[CR_NAV_OWNER_ROUTE_OFFSET + 7] = 9;
    navigation_command(&progress);
    assert(g_nav_snapshot.owner_route == 7);
    navigation_command(&man);
    assert(!g_nav_snapshot.owner_route && !g_nav_snapshot.ready);
    cr_distance_snapshot_feed(&g_distance_snapshot, &man, &complete);
    clear_maneuver();
    assert(!g_distance_snapshot.waiting && !g_nav_snapshot.owner_route && !g_nav_snapshot.parts);
    /* Owners move with actual engine slots, including a third command queued
     * during a push. Identical icon geometry must not make owners interchangeable. */
    maneuver_state_t turn = {0};
    turn.icon = ICON_TURN;
    turn.exit_angle = 90;
    g_engine.current.icon = ICON_NONE;
    g_nav_snapshot.owner_route = 1;
    g_nav_snapshot.owner_maneuver = 1;
    engine_apply_maneuver(&turn);
    g_scene_decoder.ready = 1;
    cp_scene_decision_t *scene = &g_scene_decoder.current;
    scene->route = 1;
    scene->maneuver = 1;
    scene->active = 1;
    scene->view = CP_VIEW_KDK;
    scene->style.valid = 1;
    scene->style.road_class = 3;
    scene->lanes.count = 1;
    scene->lanes.event_index = 11;
    scene->lanes.showing = 1;
    engine_update_decisions();
    assert(g_engine.current_navigation.maneuver_generation == 1);
    assert(g_engine.current_navigation.style.valid &&
           g_engine.current_navigation.lanes.event_index == 11);
    engine_refresh_maneuver(&turn);
    assert(g_engine.current_navigation.lanes.event_index == 11);
    navigation_command(&man);
    g_nav_snapshot.owner_route = 1;
    g_nav_snapshot.owner_maneuver = 2;
    engine_apply_maneuver(&turn);
    scene->maneuver = 2;
    scene->lanes.event_index = 22;
    engine_update_decisions();
    assert(g_engine.current_navigation.lanes.event_index == 11 &&
           g_engine.next_navigation.lanes.event_index == 22);
    navigation_command(&man);
    g_nav_snapshot.owner_route = 1;
    g_nav_snapshot.owner_maneuver = 3;
    engine_apply_maneuver(&turn);
    assert(g_engine.has_pending);
    engine_update_decisions();
    assert(!g_engine.pending_navigation.lanes.count);
    scene->maneuver = 3;
    scene->lanes.event_index = 33;
    engine_update_decisions();
    assert(g_engine.pending_navigation.lanes.event_index == 33);
    engine_tick();
    assert(g_engine.current_navigation.lanes.event_index == 22 &&
           g_engine.next_navigation.lanes.event_index == 33);
    assert(!g_engine.pending_navigation.maneuver_generation);
    engine_tick();
    assert(g_engine.current_navigation.maneuver_generation == 3 &&
           g_engine.current_navigation.lanes.event_index == 33);
    fixture_ms += CP_NAV_FRESH_MS + 1;
    engine_update_decisions();
    assert(g_engine.current_navigation.style.valid &&
           g_engine.current_navigation.lanes.event_index == 33);
    scene->active = 0;
    engine_update_decisions();
    assert(!g_engine.current_navigation.style.valid && !g_engine.current_navigation.lanes.count &&
           g_engine.current_navigation.view == CP_VIEW_NONE);
    clear_maneuver();
    assert(!g_engine.current_navigation.route_generation &&
           !g_engine.next_navigation.route_generation &&
           !g_engine.pending_navigation.route_generation);
    return 0;
}
