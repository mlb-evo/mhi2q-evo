/* Execute production maneuver timing/window/camera/arrival code at fixed clocks.
 * CPU receiver output is geometry data; stock GPU programs are not executed. */
#include "../tools/maneuver/live_animation_receiver.hpp"
#include "../src/maneuver_render/render.h"
#include "../src/maneuver_render/stock_route_geometry.h"
#include "../src/maneuver_render/stock_visibility.h"
#include "../src/maneuver_render/stock_original.h"
#include "../src/maneuver_render/stock_animation_time.h"
#include <cstring>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>
namespace {
unsigned frames, cases, arrival_frames;
double clock_seconds;
cr_stock_reveal_t reveal = {0, 0, 1, 0};
cr_distance_t current_distance = {CR_DISTANCE_UNKNOWN, 0}, next_distance = {CR_DISTANCE_UNKNOWN, 0};
bool recorded;
const char *phase;
FILE *output;
route_mesh_t reference;
replay::Result tick(maneuver_state_t &current, const maneuver_state_t *next, float step,
                    bool capture, unsigned index) {
    clock_seconds += step / 30;
    replay::begin_frame(step);
    cr_stock_reveal_tick(&reveal, render_clock_ms());
    render_set_global_alpha(reveal.alpha);
    maneuver_set_distance(current_distance, next_distance);
    maneuver_prepare_frame(&current, next);
    maneuver_draw(&current, next);
    replay::Result result = replay::end_frame();
    ++frames;
    arrival_frames += result.arrival_draws > 0;
    bool boundary =
        (!std::strcmp(phase, "appearance") && !maneuver_is_animating() && !reveal.active) ||
        (!std::strcmp(phase, "handoff") && !maneuver_is_pushing()) ||
        (!std::strcmp(phase, "settling") && maneuver_is_presentationally_settled());
    if ((capture && (index % 3 == 0 || boundary)) || result.failed) {
        replay::write_frame(output, phase, clock_seconds, recorded);
        recorded = true;
    }
    if (result.failed) {
        std::fflush(output);
    }
    assert(!result.failed);
    if ((!result.route_vertices || !result.road_triangles) && !result.arrival_draws) {
        std::fprintf(output,
                     "\n{\"empty\":{\"icon\":%d,\"next\":%d,\"phase\":\"%s\",\"slide\":%.9g,"
                     "\"metres\":%d,\"vertices\":%u,\"roads\":%u}}\n",
                     current.icon, next ? next->icon : 0, phase, (double)maneuver_get_slide(),
                     current_distance.remaining_m, result.route_vertices, result.road_triangles);
        std::fflush(output);
    }
    assert((result.route_vertices > 0 && result.road_triangles > 0) || result.arrival_draws > 0);
    if (current.icon == ICON_ARRIVED && !next) {
        assert(result.arrival_draws == 1 && result.route_vertices == 0 &&
               result.road_triangles == 0);
        assert(result.arrival_direction == current.direction);
    }
    assert(render_get_global_alpha() >= 0 && render_get_global_alpha() <= 1);
    if (std::strcmp(phase, "appearance")) {
        assert(render_get_global_alpha() == 1);
    }
    return result;
}
void enter(maneuver_state_t &state, float step, bool capture) {
    current_distance = {200, 200};
    next_distance = cr_distance_unknown();
    replay::set_scenes(&state, nullptr);
    maneuver_set_slide(1);
    cr_stock_reveal_begin(&reveal, render_clock_ms(), cr_stock_original_visibility()->blend_in_ms);
    phase = "appearance";
    unsigned i = 0;
    replay::Result settled;
    do {
        settled = tick(state, nullptr, step, capture, i++);
        assert(i < 1000);
    } while (maneuver_is_animating() || reveal.active);
    assert(maneuver_get_slide() == 1);
    if (state.icon == ICON_APPROACH) {
        assert(cr_stock_route_mesh(replay::current_route(), &reference, cr_stock_route_base_y(),
                                   cr_stock_route_top_y(), 0, 1, 1, 1, 1, 0, 0, -1));
        float max_z = -INFINITY;
        for (int vertex = 0; vertex < reference.vert_count; ++vertex) {
            max_z = std::fmax(max_z, reference.verts[vertex * 6 + 2]);
        }
        assert(std::fabs(settled.max_z - max_z) < 1e-4f);
    }
    phase = "distance";
    for (unsigned i = 0; i < 48; ++i) {
        current_distance.remaining_m = 200 - int(i) * 4;
        tick(state, nullptr, step, capture, i);
    }
}
void handoff(maneuver_state_t &current, maneuver_state_t &next, float step, bool capture,
             bool dropped_frame = false) {
    next_distance = {(current.icon + next.icon) % 2 ? 0 : 80, 200};
    replay::set_scenes(&current, &next);
    int from_icon = current.icon;
    replay::Result final_handoff;
    uint32_t started_ms = render_clock_ms();
    maneuver_start_push();
    phase = "handoff";
    unsigned i = 0;
    do {
        if (i == 12 && next_distance.remaining_m > 0) {
            next_distance.remaining_m = 40;
        }
        float frame_step = dropped_frame && i == 10 ? 7.5f : step;
        final_handoff = tick(current, &next, frame_step, capture, i++);
        uint32_t elapsed_ms = render_clock_ms() - started_ms;
        /* Independent profile expectation: every road/family reaches the
         * endpoint at 1500 ms, including a dropped frame and metre updates. */
        float expected = elapsed_ms < 1500 ? 1 + (float)elapsed_ms / 1500 : 2;
        assert(std::fabs(maneuver_get_slide() - expected) < 2e-6f);
        assert(bool(maneuver_is_pushing()) == (elapsed_ms < 1500));
        assert(i < 2000);
    } while (maneuver_is_pushing());
    replay::commit(&next);
    current = next;
    current_distance = next_distance;
    next_distance = cr_distance_unknown();
    replay::set_scenes(&current, nullptr);
    phase = "settling";
    i = 0;
    replay::Result settled;
    do {
        settled = tick(current, nullptr, step, capture, i++);
        assert(i < 1000);
    } while (!maneuver_is_presentationally_settled());
    if (from_icon == ICON_ARRIVED && current.icon != ICON_ARRIVED) {
        /* The bitmap-to-KDK layer uses NEXT distance before commit. Its mesh
         * must not jump when that same distance becomes current. */
        assert(std::fabs(final_handoff.min_x - settled.min_x) < 1e-4f);
        assert(std::fabs(final_handoff.max_x - settled.max_x) < 1e-4f);
        assert(std::fabs(final_handoff.min_z - settled.min_z) < 1e-4f);
        assert(std::fabs(final_handoff.max_z - settled.max_z) < 1e-4f);
    }
    if (current.icon == ICON_ARRIVED) {
        assert(settled.arrival_draws == 1 && settled.arrival_direction == current.direction);
    }
    assert(!maneuver_is_animating() && !maneuver_is_pushing());
    assert(!maneuver_needs_redraw());
    ++cases;
}
maneuver_state_t state(int icon, int side) {
    maneuver_state_t m = {};
    m.icon = icon;
    m.driving_side = side;
    m.direction = side ? 1 : -1;
    m.bap_geometry = 1;
    m.exit_angle = icon == ICON_ROUNDABOUT ? 96.5f : icon == ICON_TURN ? 179.5f : 90;
    return m;
}
void distance_precision() {
    maneuver_state_t a = state(ICON_APPROACH, 0);
    replay::set_scenes(&a, nullptr);
    maneuver_set_slide(1);
    phase = "distance";
    current_distance = {200, 200};
    next_distance = cr_distance_unknown();
    float full = tick(a, nullptr, 1, false, 0).min_z;
    current_distance.remaining_m = 199;
    float one = tick(a, nullptr, 1, false, 0).min_z;
    current_distance.remaining_m = 198;
    float two = tick(a, nullptr, 1, false, 0).min_z;
    assert(one > full + .001f && two > one + .001f);
    current_distance.remaining_m = 0;
    assert(tick(a, nullptr, 1, false, 0).min_z > full + .8f);
    current_distance = cr_distance_unknown();
    assert(std::fabs(tick(a, nullptr, 1, false, 0).min_z - full) < .0001f);
}
} // namespace
int main() {
    output = stdout;
    std::fputs("{\"frames\":[\n", output);
    distance_precision();
    // A continuous, inspectable story at the renderer's normal 30 fps clock.
    const int story[] = {ICON_APPROACH, ICON_TURN,    ICON_ROUNDABOUT, ICON_ROUNDABOUT_EXIT,
                         ICON_UTURN,    ICON_MERGE,   ICON_EXIT,       ICON_LANE_CHANGE,
                         ICON_ARRIVED,  ICON_APPROACH};
    maneuver_state_t current = state(story[0], 0);
    enter(current, 1, true);
    for (unsigned i = 1; i < sizeof(story) / sizeof(story[0]); ++i) {
        maneuver_state_t next = state(story[i], 0);
        handoff(current, next, 1, true);
    }
    // Every family pair and driving side, including the 20 fps frame step.
    for (float frames_per_tick : {1.f, 1.5f}) {
        for (int side = 0; side < 2; ++side) {
            for (int from = ICON_APPROACH; from < ICON_COUNT; ++from) {
                for (int to = ICON_APPROACH; to < ICON_COUNT; ++to) {
                    maneuver_state_t a = state(from, side), b = state(to, side);
                    enter(a, frames_per_tick, false);
                    handoff(a, b, frames_per_tick, false);
                }
            }
        }
    }
    // Centered arrival uses the far edge of the same marker, at both clocks.
    for (float frames_per_tick : {1.f, 1.5f}) {
        maneuver_state_t a = state(ICON_APPROACH, 0), b = state(ICON_ARRIVED, 0);
        b.direction = 0;
        enter(a, frames_per_tick, false);
        handoff(a, b, frames_per_tick, false);
    }
    // Irregular delivery must not change the handoff duration or endpoint.
    for (float frames_per_tick : {1.f, 1.5f}) {
        maneuver_state_t a = state(ICON_ROUNDABOUT, 0), b = state(ICON_UTURN, 0);
        enter(a, frames_per_tick, false);
        handoff(a, b, frames_per_tick, false, true);
    }
    maneuver_state_t cleared = {};
    replay::set_scenes(&cleared, nullptr);
    replay::begin_frame(1);
    maneuver_prepare_frame(&cleared, nullptr);
    maneuver_draw(&cleared, nullptr);
    replay::Result empty = replay::end_frame();
    assert(!empty.failed && empty.route_vertices == 0);
    replay::shutdown();
    std::fprintf(output, "\n],\"checks\":{\"frames\":%u,\"handoffs\":%u,\"arrival_frames\":%u}}\n",
                 frames, cases, arrival_frames);
    return 0;
}
