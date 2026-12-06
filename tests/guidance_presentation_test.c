/* Actual production dispatch, controlled draw receivers; no GL or map access. */
#define main unused_renderer_main
#include "../src/maneuver_render/main.c"
#undef main
#include <assert.h>
#include <string.h>
static unsigned diagrams, exits, settled, ticks, last_slot;
static char last_identifier[CP_EXIT_IDENTIFIER_CAPACITY];
static float alpha = 1, fraction, exit_alpha, diagram_alpha;
static cr_distance_t received_distance;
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
void render_exitview(const char *identifier, unsigned slot) {
    ++exits;
    strcpy(last_identifier, identifier);
    last_slot = slot;
    exit_alpha = alpha;
}
int main(void) {
    engine_draw_presentation();
    assert(diagrams == 1 && !exits && !ticks);
    g_engine.current_navigation.view = CP_VIEW_EXIT;
    strcpy(g_engine.current_navigation.exit_identifier, "80-0903-1800-2810");
    engine_draw_presentation();
    assert(exits == 1 && !strcmp(last_identifier, "80-0903-1800-2810") && last_slot == 0 &&
           exit_alpha == 1 && alpha == 1);
    g_engine.has_next = 1;
    g_engine.phase = ENGINE_PUSHING;
    fraction = .25f;
    g_distance_next = (cr_distance_t){25, 100};
    engine_draw_presentation();
    assert(exits == 2 && settled == 1 && exit_alpha == .75f && diagram_alpha == .25f &&
           received_distance.remaining_m == 25 && alpha == 1);
    g_engine.current_navigation.view = CP_VIEW_KDK;
    g_engine.next_navigation.view = CP_VIEW_EXIT;
    strcpy(g_engine.next_navigation.exit_identifier, "80-0900-1703");
    fraction = .5f;
    engine_draw_presentation();
    assert(!strcmp(last_identifier, "80-0900-1703") && last_slot == 1 && exit_alpha == .5f &&
           diagram_alpha == .5f && alpha == 1);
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
    strcpy(g_scene_decoder.current.exit_identifiers.general, "80-0903-1913-2800");
    strcpy(g_scene_decoder.current.exit_identifiers.reduced, "80-0901-1911-2800");
    g_scene_decoder.current.diagram.valid = 1;
    g_scene_decoder.current.diagram.exit_angle = -90;
    g_scene_decoder.current.diagram.count = 1;
    g_scene_decoder.current.diagram.sides[0] = 0;
    g_engine.next_navigation.route_generation = 1;
    g_engine.next_navigation.maneuver_generation = 2;
    engine_receive_decision(&g_engine.next_navigation, &g_engine.next);
    /* The slot keeps the general identifier, which the ExitView draws. */
    assert(!strcmp(g_engine.next_navigation.exit_identifier, "80-0903-1913-2800"));
    maneuver_state_t raw = {0};
    raw.icon = ICON_TURN;
    raw.exit_angle = -90;
    maneuver_state_t schematic = cr_nav_context_maneuver(&g_engine.next_navigation, &raw);
    assert(schematic.exit_angle == -90 && schematic.junction_angle_count == 1 &&
           schematic.junction_angles[0] == 0);
    assert(!raw.junction_angle_count); /* Original phone/animation identity is retained. */
    g_scene_decoder.current.maneuver = 3;
    strcpy(g_scene_decoder.current.exit_identifiers.general, "80-0900-1703");
    engine_receive_decision(&g_engine.next_navigation, &g_engine.next);
    assert(!strcmp(g_engine.next_navigation.exit_identifier, "80-0903-1913-2800"));
    g_scene_decoder.current.active = 0;
    engine_receive_decision(&g_engine.next_navigation, &g_engine.next);
    assert(!g_engine.next_navigation.exit_identifier[0] &&
           g_engine.next_navigation.view == CP_VIEW_NONE);
    return 0;
}
