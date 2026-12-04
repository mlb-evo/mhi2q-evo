/* Actual PSF axes through production transition/camera/extrusion. Phone fixes
 * and maneuver sequence are controlled test inputs, not a captured drive. */
#include "../tools/maneuver/live_animation_receiver.hpp"
#include "../src/maneuver_render/stock_original.h"
#include "../src/maneuver_render/render.h"
#include <cassert>
#include <cmath>
#include <cstdio>
static double angle(double x, double y) {
    return std::atan2(x, y) * 180 / 3.14159265358979323846;
}
static double delta(double x) {
    while (x > 180) {
        x -= 360;
    }
    while (x < -180) {
        x += 360;
    }
    return x;
}
static cr_stock_psf_scene_t candidate(const cr_stock_psf_area_t &area, uint32_t entry,
                                      uint32_t exit, uint64_t owner, maneuver_state_t &state) {
    const cr_map_edge_t *incoming = nullptr, *outgoing = nullptr;
    const uint32_t node = 0x90957d;
    for (size_t i = 0; i < area.graph.count; ++i) {
        if (area.edges[i].id == entry) {
            incoming = area.edges + i;
        }
        if (area.edges[i].id == exit) {
            outgoing = area.edges + i;
        }
    }
    assert(incoming && outgoing);
    auto tangent = [&](const cr_map_edge_t *e) {
        bool forward = e->nodes[0] == node;
        assert(forward || e->nodes[1] == node);
        cr_map_point_t a = e->points[forward ? 0 : e->count - 1],
                       b = e->points[forward ? 1 : e->count - 2];
        return cr_map_point_t{b.x - a.x, b.y - a.y};
    };
    auto vector = tangent(incoming), out = tangent(outgoing);
    auto origin = incoming->points[incoming->nodes[0] == node ? 0 : incoming->count - 1];
    double course = angle(-vector.x, -vector.y);
    cr_map_guidance_t guidance = {};
    guidance.now_ms = 10000;
    guidance.fix_ms = guidance.distance_ms = 9900;
    guidance.active = guidance.has_exit_angle = guidance.has_junction_angles = guidance.fix_valid =
        1;
    guidance.route_generation = 7;
    guidance.maneuver_generation = owner;
    guidance.position = {origin.x + vector.x * .5, origin.y + vector.y * .5};
    guidance.course_deg = course < 0 ? course + 360 : course;
    guidance.speed_m_s = 10;
    guidance.distance_m = std::hypot(vector.x, vector.y) * .5;
    state = {};
    state.icon = ICON_TURN;
    state.exit_angle = (float)std::round(delta(angle(out.x, out.y) - course));
    for (size_t i = 0; i < area.graph.count; ++i) {
        const auto *e = area.edges + i;
        if (e != incoming && e != outgoing && (e->nodes[0] == node || e->nodes[1] == node)) {
            auto v = tangent(e);
            state.junction_angles[state.junction_angle_count++] =
                (float)std::round(delta(angle(v.x, v.y) - course));
        }
    }
    guidance.maneuver = state;
    auto match = cr_map_match(&area.graph, &guidance);
    assert(match.reason == CR_MAP_MATCHED);
    cr_nav_snapshot_t source = {};
    source.route_generation = 7;
    source.maneuver_generation = owner;
    source.maneuver = state;
    cr_stock_psf_scene_t result = {};
    assert(cr_stock_psf_scene_build(&area, &match, &source, &result));
    return result;
}
int main(int argc, char **argv) {
    assert(argc == 2);
    auto *reader = cr_stock_psf_open(argv[1]);
    assert(reader);
    cp_nav_fix fix = {1, 9900, 569499905, 241002608, 330642, 10000, 1};
    cr_stock_psf_area_t area = {};
    assert(cr_stock_psf_query(reader, &fix, 110, &area));
    maneuver_state_t current = {}, next = {};
    auto first = candidate(area, 0x909524, 0x909527, 8, current);
    auto second = candidate(area, 0x909527, 0x909524, 9, next);
    std::fputs("{\"provenance\":\"Real PSF; synthetic phone sequence; CPU geometry projection, no "
               "GPU shading\",\"frames\":[",
               stdout);
    bool comma = false;
    unsigned frames = 0;
    auto tick = [&](const char *stage, const maneuver_state_t *target) {
        replay::begin_frame(1);
        maneuver_set_distance({80, 200}, {80, 200});
        maneuver_prepare_frame(&current, target);
        maneuver_draw(&current, target);
        auto result = replay::end_frame();
        assert(!result.failed && result.route_vertices && result.road_triangles);
        replay::write_frame(stdout, stage, frames++ / 30., comma);
        comma = true;
    };
    replay::set_scenes(&current, nullptr, &first);
    assert(replay::uses_map(0));
    maneuver_set_slide(1);
    for (unsigned i = 0; i < 3; ++i) {
        tick("psf_current", nullptr);
    }
    replay::set_scenes(&current, &next, &first, &second);
    assert(replay::uses_map(0) && replay::uses_map(1));
    maneuver_start_push();
    do {
        tick("psf_handoff", &next);
        assert(frames < 200);
    } while (maneuver_is_pushing());
    replay::commit(&next);
    current = next;
    replay::set_scenes(&current, nullptr, &second);
    assert(replay::uses_map(0));
    do {
        tick("psf_settling", nullptr);
        assert(frames < 300);
    } while (!maneuver_is_presentationally_settled());
    tick("psf_next", nullptr);
    /* Revoking a mapped pair mid-push must also remain a valid animated route
     * and preserve camera-coordinate continuity at the eventual CP commit. */
    next = {};
    next.icon = ICON_TURN;
    next.exit_angle = 3;
    next.junction_angle_count = 1;
    next.junction_angles[0] = 88;
    auto third = first;
    third.maneuver_generation = 10;
    replay::set_scenes(&current, &next, &second, &third);
    maneuver_start_push();
    unsigned fallback_frame = 0;
    do {
        if (fallback_frame++ == 12) {
            replay::set_scenes(&current, &next);
            assert(!replay::uses_map(0) && !replay::uses_map(1));
        }
        tick("fallback_handoff", &next);
        assert(frames < 400);
    } while (maneuver_is_pushing());
    replay::commit(&next);
    current = next;
    replay::set_scenes(&current, nullptr);
    do {
        tick("fallback_settling", nullptr);
        assert(frames < 500);
    } while (!maneuver_is_presentationally_settled());
    std::printf(
        "],\"checks\":{\"frames\":%u,\"handoffs\":2,\"psf_handoffs\":1,\"revoked_handoffs\":1}}\n",
        frames);
    replay::shutdown();
    cr_stock_psf_area_free(&area);
    cr_stock_psf_close(reader);
    return 0;
}
