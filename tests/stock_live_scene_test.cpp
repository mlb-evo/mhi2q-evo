#include "../src/maneuver_render/scene/scene.h"
#include "../src/maneuver_render/render.h"
#include "../src/maneuver_render/stock_kdk_camera.h"
#include "../src/maneuver_render/stock_original.h"
#include "../src/maneuver_render/stock_runtime_math.h"
#include "../src/maneuver_render/stock_route_geometry.h"
#include "../src/maneuver_render/visual_style.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
static route_mesh_t projected_mesh;
static unsigned painted;
static float pavement_extent_x;
static int transforms;
extern "C" {
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 0;
}
int cp_log_puts(const char *text) {
    (void)text;
    return 0;
}
void render_push_mask_transform(float x, float y, float c, float s) {
    assert(std::isfinite(x) && std::isfinite(y) && std::isfinite(c) && std::isfinite(s));
    ++transforms;
}
void render_pop_mask_transform(void) {
    assert(transforms == 1);
    --transforms;
}
void render_set_mask_entry_fade(float, float) {}
void render_set_mask_direction_fade(float, float, float, float, float) {}
void render_begin_outline_mask(void) {}
void render_end_outline_mask(void) {}
void render_stock_road_triangles(const float *xy, unsigned count, const float rgba[4]) {
    assert(count && count % 3 == 0 && transforms == 1);
    for (unsigned i = 0; i < count * 2; ++i) {
        assert(std::isfinite(xy[i]));
    }
    for (unsigned i = 0; i < 4; ++i) {
        assert(rgba[i] >= 0 && rgba[i] <= 1);
    }
    for (unsigned i = 0; i < count; ++i) {
        pavement_extent_x = std::fmax(pavement_extent_x, std::fabs(xy[i * 2]));
    }
    painted += count / 3;
}
}
int main() {
    cr_scene_t *current = cr_scene_create(), *next = cr_scene_create();
    assert(current && next);
    cr_scene_view_t view = {};
    float mv[16], scale = cr_stock_original_units();
    assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), scale, 328.f / 181, 0, 0, 0, 0,
                                    view.projection, mv));
    // Production popup translation, applied homogeneously.
    for (unsigned c = 0; c < 4; ++c) {
        view.projection[c * 4 + 1] -= .25f * view.projection[c * 4 + 3];
    }
    unsigned scenes = 0, unframed = 0;
    for (int icon = ICON_APPROACH; icon < ICON_COUNT; ++icon) {
        for (int side = 0; side < 2; ++side) {
            for (int angle = -180; angle <= 180; angle += 15) {
                cr_scene_input_t a = {};
                a.generation = ++scenes;
                a.maneuver.icon = icon;
                a.maneuver.driving_side = side;
                a.maneuver.direction = side ? 1 : -1;
                a.maneuver.exit_angle = angle;
                a.maneuver.bap_geometry = 1;
                assert(cr_scene_prepare(current, &a, &view));
                cr_scene_info_t saved = *cr_scene_info(current);
                assert(saved.command_count > 0 && saved.fallback == CR_SCENE_FALLBACK_NONE);
                unframed += !saved.framed;
                assert(saved.framed);
                assert(cr_scene_prepare(current, &a, &view));
                assert(cr_scene_info(current)->builds == saved.builds);
                cr_scene_input_t b = a;
                b.generation += 10000;
                b.maneuver.icon = icon == ICON_ROUNDABOUT_EXIT ? ICON_TURN : icon + 1;
                b.maneuver.exit_angle = -angle;
                assert(cr_scene_prepare(next, &b, &view));
                assert(cr_scene_info(current)->mesh_hash == saved.mesh_hash);
                float bounds[4], exit_bounds[4];
                assert(cr_scene_project_bounds(current, view.projection, bounds, exit_bounds));
                assert(bounds[0] >= 67 - .01f && bounds[1] >= 35 - .01f);
                assert(bounds[2] <= 261 + .01f && bounds[3] <= 172 + .01f);
                for (unsigned i = 0; i < 4; ++i) {
                    assert(std::isfinite(bounds[i]) && std::isfinite(exit_bounds[i]));
                }
                const route_path_t *route = cr_scene_route(current);
                assert(cr_stock_route_mesh(route, &projected_mesh, cr_stock_route_base_y(),
                                           cr_stock_route_top_y(), 0, 1, 1, 1, 1,
                                           saved.route_elevation, saved.route_elevation, -1));
                for (int i = 0; i < projected_mesh.vert_count; ++i) {
                    const float *v = projected_mesh.verts + i * 6;
                    if (v[2] + saved.camera_y < -.38f &&
                        projected_mesh.path_dist[i] < route->total_length - .06f) {
                        continue;
                    }
                    const float *m = view.projection;
                    float z = m[2] * v[0] + m[6] * v[1] + m[10] * v[2] + m[14];
                    float w = m[3] * v[0] + m[7] * v[1] + m[11] * v[2] + m[15];
                    assert(w > 0 && z >= -w - 1e-5f && z <= w + 1e-5f);
                }
                for (unsigned t = 0; t <= 8; ++t) {
                    float yaw = t * .392699081698724f;
                    painted = 0;
                    cr_scene_paint(current, t * .1f, -t * .05f, std::cos(yaw), std::sin(yaw));
                    cr_scene_paint(next, -t * .1f, t * .05f, std::cos(yaw), std::sin(yaw));
                    assert(painted > 0 && transforms == 0);
                    float clip[16], view3d[16], normal[16], native[16], native_view[16];
                    assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), scale, 328.f / 181,
                                                    .1f, -.2f, yaw, t * .05f, clip, view3d));
                    assert(cr_stock_runtime_matrices(clip, view3d, scale, native, native_view,
                                                     normal));
                }
            }
        }
    }
    // A verified class changes pavement and OEM arrow width, preserving the tip.
    cr_scene_input_t straight = {};
    straight.maneuver.icon = ICON_APPROACH;
    straight.route_generation = 7;
    straight.maneuver_generation = 8;
    assert(cr_scene_prepare(current, &straight, &view));
    pavement_extent_x = 0;
    cr_scene_paint(current, 0, 0, 1, 0);
    float default_width = pavement_extent_x;
    route_path_t default_path = *cr_scene_route(current);
    straight.road_style = {7, 8, 1, 10000, 1, 0};
    assert(cr_scene_prepare(current, &straight, &view));
    assert(cr_scene_info(current)->road_class_verified && cr_scene_info(current)->road_class == 0);
    pavement_extent_x = 0;
    cr_scene_paint(current, 0, 0, 1, 0);
    assert(pavement_extent_x > default_width);
    const route_path_t *wide_path = cr_scene_route(current);
    assert(cr_scene_info(current)->arrow_scale == 1.5f && wide_path->arrow_scale == 1.5f);
    float base_head = cr_stock_route_head_length(CR_STYLE_ARROW_WIDTH);
    assert(std::fabs(wide_path->arrow_x - default_path.arrow_x) < 1e-6f);
    assert(std::fabs(wide_path->arrow_y + base_head * wide_path->arrow_scale -
                     (default_path.arrow_y + base_head)) < 1e-6f);
    unsigned style_builds = cr_scene_info(current)->builds;
    straight.road_style.fix_ms++;
    assert(cr_scene_prepare(current, &straight, &view));
    assert(cr_scene_info(current)->builds == style_builds);
    cr_stock_road_style_t retained;
    assert(cr_scene_road_style(current, 7, 8, &retained) && retained.fix_ms == 10001);
    assert(!cr_scene_road_style(current, 7, 9, &retained));
    straight.road_style.valid = 0;
    assert(cr_scene_prepare(current, &straight, &view));
    assert(!cr_scene_info(current)->road_class_verified);
    assert(cr_scene_road_style(current, 7, 8, &retained) && !retained.valid);
    assert(cr_scene_info(current)->builds == style_builds + 1);
    straight.road_style = {7, 9, 1, 10000, 1, 0};
    assert(cr_scene_prepare(current, &straight, &view));
    assert(!cr_scene_info(current)->road_class_verified);
    straight.road_style.maneuver_generation = 8;
    straight.maneuver.exit_angle = 90;
    straight.maneuver.icon = ICON_TURN;
    assert(cr_scene_prepare(current, &straight, &view));
    assert(!cr_scene_info(current)->road_class_verified); // No class inferred for an exit.
    cr_scene_input_t crowded = {};
    crowded.generation = 100000;
    crowded.maneuver.icon = ICON_TURN;
    crowded.maneuver.exit_angle = 90;
    crowded.maneuver.junction_angle_count = MAX_JUNCTION_ANGLES;
    for (int i = 0; i < MAX_JUNCTION_ANGLES; ++i) {
        crowded.maneuver.junction_angles[i] = -171 + i * 18;
    }
    assert(cr_scene_prepare(current, &crowded, &view));
    cr_scene_paint(current, 0, 0, 1, 0);
    crowded.maneuver.exit_angle = NAN;
    assert(!cr_scene_prepare(current, &crowded, &view));
    assert(!cr_scene_route(current));
    cr_scene_destroy(current);
    cr_scene_destroy(next);
    cr_stock_original_shutdown();
    std::printf("%u scene pairs passed; %u require additional camera fitting\n", scenes, unframed);
    return 0;
}
