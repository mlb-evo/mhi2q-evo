/* Actual production dispatch, controlled draw receivers; no GL or map access. */
#define main unused_renderer_main
#include "../src/maneuver_render/main.c"
#undef main
#include <assert.h>
static unsigned diagrams, exits, settled, ticks, last_lanes, last_mask, last_slot, last_direction;
static unsigned last_secondary, last_selected;
static float alpha = 1, fraction, exit_alpha, diagram_alpha;
static cr_distance_t received_distance;
static uint64_t last_map;
float render_get_global_alpha(void) {
    return alpha;
}
void render_set_global_alpha(float value) {
    alpha = value;
}
void maneuver_draw(const maneuver_state_t *current, const maneuver_state_t *next) {
    assert(current == &g_engine.current);
    assert(!next || next == &g_engine.next);
    ++diagrams;
}
void maneuver_tick_animation(void) {
    ++ticks;
}
float maneuver_handoff_fraction(void) {
    return fraction;
}
void maneuver_draw_settled(const maneuver_state_t *s, cr_distance_t distance, float value) {
    assert(s == &g_engine.current || s == &g_engine.next);
    ++settled;
    diagram_alpha = value;
    received_distance = distance;
}
void render_exitview(const cp_exit_lane_fan_t *fan, const cr_stock_psf_scene_t *map,
                     unsigned slot) {
    last_map = map ? map->key : 0;
    ++exits;
    last_direction = fan->directions[0];
    last_secondary = fan->secondary[0];
    last_selected = fan->selected;
    last_lanes = fan->count;
    last_mask = fan->recommended;
    last_slot = slot;
    exit_alpha = alpha;
}
int main(void) {
    engine_draw_presentation();
    assert(diagrams == 1 && !exits && !ticks);
    g_engine.current_navigation.view = CP_VIEW_EXIT;
    g_engine.current_navigation.lanes.count = 3;
    g_engine.current_navigation.exit_recommended = 4;
    g_engine.current_navigation.exit_direction = CP_EXIT_DIRECTION_STRAIGHT;
    g_engine.current_navigation.exit_directions[0] = CP_EXIT_DIRECTION_STRAIGHT;
    engine_draw_presentation();
    assert(exits == 1 && last_direction == CP_EXIT_DIRECTION_STRAIGHT && last_lanes == 3 &&
           last_mask == 4 && last_slot == 0 && exit_alpha == 1 && alpha == 1);
    g_engine.has_next = 1;
    g_engine.phase = ENGINE_PUSHING;
    fraction = .25f;
    g_distance_next = (cr_distance_t){25, 100};
    engine_draw_presentation();
    assert(exits == 2 && settled == 1 && exit_alpha == .75f && diagram_alpha == .25f &&
           received_distance.remaining_m == 25 && alpha == 1);
    g_engine.current_navigation.view = CP_VIEW_KDK;
    g_engine.next_navigation.view = CP_VIEW_EXIT;
    g_engine.next_navigation.lanes.count = 2;
    g_engine.next_navigation.exit_recommended = 1;
    g_engine.next_navigation.exit_direction = CP_EXIT_DIRECTION_BIFURCATION_LEFT;
    g_engine.next_navigation.exit_directions[0] = CP_EXIT_DIRECTION_BIFURCATION_LEFT;
    fraction = .5f;
    engine_draw_presentation();
    assert(last_direction == CP_EXIT_DIRECTION_BIFURCATION_LEFT && last_lanes == 2 &&
           last_mask == 1 && last_slot == 1 && exit_alpha == .5f && diagram_alpha == .5f &&
           alpha == 1);
    g_engine.phase = ENGINE_MATCHING;
    unsigned before = exits;
    engine_draw_presentation();
    assert(exits == before && diagram_alpha == 1);
    /* The latest decoder cannot overwrite an outgoing slot's own direction. */
    g_scene_decoder.ready = 1;
    g_scene_decoder.current.active = 1;
    g_scene_decoder.current.route = 1;
    g_scene_decoder.current.maneuver = 2;
    g_scene_decoder.current.view = CP_VIEW_EXIT;
    g_scene_decoder.current.map.route_generation = 1;
    g_scene_decoder.current.map.maneuver_generation = 2;
    g_scene_decoder.current.map.key = 42;
    g_scene_decoder.current.exit_direction = CP_EXIT_DIRECTION_BIFURCATION_RIGHT;
    g_scene_decoder.current.exit_directions[0] = CP_EXIT_DIRECTION_STRAIGHT;
    g_scene_decoder.current.exit_secondary[0] = CP_EXIT_DIRECTION_BIFURCATION_RIGHT;
    g_scene_decoder.current.exit_directions[1] = CP_EXIT_DIRECTION_BIFURCATION_RIGHT;
    g_scene_decoder.current.diagram.valid = 1;
    g_scene_decoder.current.diagram.exit_angle = -90;
    g_scene_decoder.current.diagram.count = 1;
    g_scene_decoder.current.diagram.sides[0] = 0;
    g_engine.next_navigation.route_generation = 1;
    g_engine.next_navigation.maneuver_generation = 2;
    engine_receive_decision(&g_engine.next_navigation, &g_engine.next);
    assert(g_engine.next_navigation.exit_direction == CP_EXIT_DIRECTION_BIFURCATION_RIGHT);
    assert(g_engine.next_navigation.exit_directions[1] == CP_EXIT_DIRECTION_BIFURCATION_RIGHT);
    assert(g_engine.next_navigation.exit_secondary[0] == CP_EXIT_DIRECTION_BIFURCATION_RIGHT);
    draw_owned_exit(&g_engine.next_navigation, &g_engine.next, 1);
    assert(last_secondary == CP_EXIT_DIRECTION_BIFURCATION_RIGHT &&
           last_selected == CP_EXIT_DIRECTION_BIFURCATION_RIGHT && last_map == 42);
    maneuver_state_t raw = {0};
    raw.icon = ICON_TURN;
    raw.exit_angle = -90;
    maneuver_state_t schematic = cr_nav_context_maneuver(&g_engine.next_navigation, &raw);
    assert(schematic.exit_angle == -90 && schematic.junction_angle_count == 1 &&
           schematic.junction_angles[0] == 0);
    assert(!raw.junction_angle_count); /* Original phone/animation identity is retained. */
    draw_owned_exit(&g_engine.next_navigation, &raw, 1);
    assert(last_map == 0);
    g_scene_decoder.current.maneuver = 3;
    g_scene_decoder.current.exit_direction = CP_EXIT_DIRECTION_BIFURCATION_LEFT;
    engine_receive_decision(&g_engine.next_navigation, &g_engine.next);
    assert(g_engine.next_navigation.exit_direction == CP_EXIT_DIRECTION_BIFURCATION_RIGHT);
    g_scene_decoder.current.active = 0;
    engine_receive_decision(&g_engine.next_navigation, &g_engine.next);
    assert(!g_engine.next_navigation.exit_secondary[0]);
    assert(!g_engine.next_navigation.exit_direction &&
           g_engine.next_navigation.view == CP_VIEW_NONE);
    return 0;
}
