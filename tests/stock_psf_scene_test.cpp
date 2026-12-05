/* Real C PSF -> matcher -> selected roads -> retained scene. Phone evidence is
 * controlled/synthetic; no captured drive or head-unit execution is claimed. */
#include "../src/maneuver_render/stock_psf_scene.h"
#include "../src/maneuver_render/scene/scene.h"
#include "../src/maneuver_render/stock_original.h"
#include "../src/maneuver_render/stock_kdk_camera.h"
#include "../src/maneuver_render/stock_kdk_arrow.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
static unsigned triangles;
extern "C" {
int cp_log_printf(const char *, ...) {
    return 0;
}
int cp_log_puts(const char *) {
    return 0;
}
void render_push_mask_transform(float, float, float, float) {}
void render_pop_mask_transform(void) {}
void render_set_mask_entry_fade(float, float) {}
void render_set_mask_direction_fade(float, float, float, float, float) {}
void render_begin_outline_mask(void) {}
void render_end_outline_mask(void) {}
void render_stock_road_triangles(const float *xy, unsigned n, const float color[4]) {
    assert(n && !(n % 3));
    for (unsigned i = 0; i < 2 * n; ++i) {
        assert(std::isfinite(xy[i]));
    }
    for (unsigned i = 0; i < 4; ++i) {
        assert(color[i] >= 0 && color[i] <= 1);
    }
    triangles += n / 3;
}
}
static bool paved(const cr_stock_kdk_mesh_t &mesh, float x, float y) {
    for (size_t i = 0; i < mesh.count; ++i) {
        const cr_stock_kdk_triangle_t &triangle = mesh.triangles[i];
        bool positive = false, negative = false;
        float twice_area =
            (triangle.p[1].x - triangle.p[0].x) * (triangle.p[2].y - triangle.p[0].y) -
            (triangle.p[1].y - triangle.p[0].y) * (triangle.p[2].x - triangle.p[0].x);
        if (std::fabs(twice_area) < 1e-5f) {
            continue;
        }
        for (unsigned side = 0; side < 3; ++side) {
            const cr_stock_kdk_point_t &a = triangle.p[side], &b = triangle.p[(side + 1) % 3];
            float cross = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
            positive |= cross > 1e-3f;
            negative |= cross < -1e-3f;
        }
        if (!(positive && negative)) {
            return true;
        }
    }
    return false;
}
/* Local axes from the captured P470 nodes. No geographic position or phone
 * identity is needed to reproduce either geometry failure. */
static void captured_routes(void) {
    cr_map_point_t points[][2] = {{{85, 90}, {0, 0}},      {{0, 0}, {15, -15}},
                                  {{0, 0}, {-45, 45}},     {{15, -15}, {35, -35}},
                                  {{-15, -40}, {15, -15}}, {{35, -35}, {160, -160}}};
    cr_map_edge_t edges[] = {{1, {1, 2}, 4, points[0], 2}, {2, {2, 3}, 3, points[1], 2},
                             {3, {2, 4}, 3, points[2], 2}, {4, {3, 5}, 3, points[3], 2},
                             {5, {6, 3}, 4, points[4], 2}, {6, {5, 7}, 3, points[5], 2}};
    cr_stock_psf_area_t area = {};
    area.edges = edges;
    area.graph.edges = edges;
    area.graph.count = 6;
    area.ground_scale = 1;
    area.graph.bounds[0] = area.graph.bounds[1] = -500;
    area.graph.bounds[2] = area.graph.bounds[3] = 500;
    cr_map_match_t match = {};
    match.reason = CR_MAP_MATCHED;
    match.route_generation = 7;
    match.maneuver_generation = 8;
    match.node_id = 2;
    match.incoming_edge_id = 1;
    match.outgoing_edge_id = 2;
    match.incoming_course_deg = std::atan2(-85.0, -90.0) * 180 / 3.14159265358979323846;
    cr_nav_snapshot_t source = {};
    source.route_generation = 7;
    source.maneuver_generation = 8;
    source.maneuver.icon = ICON_TURN;
    cr_stock_psf_scene_t scene = {};
    assert(cr_stock_psf_scene_build(&area, &match, &source, &scene));
    cr_stock_kdk_arrow_t arrow = {};
    assert(cr_stock_kdk_arrow_build(cr_stock_original_kdk(), 1, scene.roads, scene.count,
                                    scene.entrance, scene.exit, &arrow));
    /* A competing same-class straight road makes continuation ambiguous. */
    points[4][0] = {35, -34};
    edges[4].road_class = 3;
    assert(cr_stock_psf_scene_build(&area, &match, &source, &scene));
    assert(!cr_stock_kdk_arrow_build(cr_stock_original_kdk(), 1, scene.roads, scene.count,
                                     scene.entrance, scene.exit, &arrow));
    assert(std::strcmp(arrow.failure, "arrow-head-room") == 0);
    /* The captured 95.794 degree turn must produce a simple complete contour. */
    cr_stock_kdk_road_t roads[2] = {};
    roads[0].road_class = 4;
    roads[1].road_class = 3;
    roads[0].axis.count = roads[1].axis.count = 2;
    roads[0].axis.points[1] = {0, -140, 0};
    roads[1].axis.points[1] = {139.284744f, -14.1336403f, 0};
    assert(cr_stock_kdk_arrow_build(cr_stock_original_kdk(), 1, roads, 2, 0, 1, &arrow));
    assert(arrow.body.count > 3 && arrow.vertex_count > 0 && arrow.index_count > 0);
    cr_stock_kdk_road_t junction[4] = {roads[0], roads[1], {}, {}};
    junction[2].road_class = 3;
    junction[2].axis.count = 2;
    junction[2].axis.points[1] = {-139.284744f, 14.1336403f, 0};
    junction[3].road_class = 4;
    junction[3].axis.count = 2;
    junction[3].axis.points[1] = {2.0f, 140, 0};
    cr_stock_kdk_prepared_t prepared = {};
    cr_stock_kdk_mesh_t pavement = {};
    assert(cr_stock_kdk_prepare(cr_stock_original_kdk(), junction, 4, &prepared));
    assert(cr_stock_kdk_build(cr_stock_original_kdk(), &prepared, &pavement));
    /* Verify the changed corner, including its bevel, on the pavement mesh.
     * Native head overhang and rear closure are outside this adaptation. */
    const cr_stock_kdk_entry_t *width =
        cr_stock_kdk_find(cr_stock_original_kdk(), "ArrowLineWidth");
    const cr_stock_kdk_entry_t *bevel =
        cr_stock_kdk_find(cr_stock_original_kdk(), "ArrowBevelRadius");
    float corner_reach = 2 * (width->numbers[0] + 2 * bevel->numbers[0]);
    size_t corner_vertices = 0;
    for (size_t i = 0; i < arrow.vertex_count; ++i) {
        if (std::hypot(arrow.vertices[i].x, arrow.vertices[i].y) < corner_reach) {
            assert(paved(pavement, arrow.vertices[i].x, arrow.vertices[i].y));
            ++corner_vertices;
        }
    }
    assert(corner_vertices > 8);
    /* No room for the XML-sized corner: preserve fail-closed admission. */
    roads[0].axis.points[1].y = -20;
    assert(!cr_stock_kdk_arrow_build(cr_stock_original_kdk(), 1, roads, 2, 0, 1, &arrow));
    assert(std::strcmp(arrow.failure, "arrow-corner-room") == 0);
}
static void selected_road_sizes(void) {
    cr_stock_psf_scene_t candidate = {};
    candidate.route_generation = 7;
    candidate.maneuver_generation = 8;
    candidate.key = 1;
    candidate.icon = ICON_TURN;
    candidate.count = 3;
    candidate.entrance = 0;
    candidate.exit = 1;
    for (unsigned i = 0; i < 3; ++i) {
        candidate.roads[i].road_class = i == 2 ? 6 : 0;
        candidate.roads[i].axis.count = 2;
    }
    candidate.roads[0].axis.points[1] = {0, -140, 0};
    candidate.roads[1].axis.points[1] = {140, 0, 0};
    candidate.roads[2].axis.points[1] = {0, 140, 0};
    cr_scene_input_t input = {};
    input.route_generation = 7;
    input.maneuver_generation = 8;
    input.maneuver.icon = ICON_TURN;
    input.maneuver.exit_angle = 90;
    input.map = &candidate;
    cr_scene_view_t view = {};
    float mv[16];
    assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), cr_stock_original_units(), 328.f / 181,
                                    0, 0, 0, 0, view.projection, mv));
    for (unsigned c = 0; c < 4; ++c) {
        view.projection[4 * c + 1] -= .25f * view.projection[4 * c + 3];
    }
    cr_scene_t *scene = cr_scene_create();
    assert(scene && cr_scene_prepare(scene, &input, &view));
    assert(cr_scene_info(scene)->kind == CR_SCENE_PSF);
    assert(cr_scene_info(scene)->arrow_scale == 1.5f);
    assert(cr_scene_route(scene)->arrow_scale == 1.5f);
    candidate.roads[1].road_class = 3;
    ++candidate.key;
    assert(cr_scene_prepare(scene, &input, &view));
    assert(cr_scene_info(scene)->kind == CR_SCENE_PSF);
    assert(cr_scene_info(scene)->arrow_scale == 1);
    cr_scene_destroy(scene);
}
int main(int argc, char **argv) {
    assert(argc == 2);
    captured_routes();
    selected_road_sizes();
    cr_stock_psf_t *reader = cr_stock_psf_open(argv[1]);
    assert(reader);
    cp_nav_fix fix = {1, 9900, 569499905, 241002608, 330642, 10000, 1};
    cr_stock_psf_area_t area = {};
    assert(cr_stock_psf_query(reader, &fix, 30, &area));
    assert(area.origin_x == 2679827 && area.origin_y == 7741232 && area.graph.count == 32);
    cr_map_guidance_t input = {};
    input.now_ms = 10000;
    input.fix_ms = input.distance_ms = 9900;
    input.route_generation = 7;
    input.maneuver_generation = 8;
    input.active = input.has_exit_angle = input.has_junction_angles = input.fix_valid = 1;
    input.course_deg = 330.642;
    input.speed_m_s = 10;
    input.distance_m = 30;
    input.maneuver.icon = ICON_TURN;
    input.maneuver.exit_angle = 3;
    input.maneuver.junction_angle_count = 1;
    input.maneuver.junction_angles[0] = 88;
    cr_nav_snapshot_t source = {};
    source.route_generation = 7;
    source.maneuver_generation = 8;
    source.maneuver = input.maneuver;
    cr_map_match_t match = cr_map_match(&area.graph, &input);
    assert(match.reason == CR_MAP_MATCHED);
    assert(match.node_id && match.incoming_edge_id && match.outgoing_edge_id);
    cr_stock_psf_scene_t candidate = {};
    assert(cr_stock_psf_scene_build(&area, &match, &source, &candidate));
    assert(candidate.count == 3 && candidate.roads[candidate.entrance].road_class == 1);
    cr_scene_t *scene = cr_scene_create();
    assert(scene);
    cr_scene_input_t in = {};
    in.maneuver = source.maneuver;
    in.route_generation = 7;
    in.maneuver_generation = 8;
    cr_scene_view_t view = {};
    float mv[16];
    assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), cr_stock_original_units(), 328.f / 181,
                                    0, 0, 0, 0, view.projection, mv));
    for (unsigned c = 0; c < 4; ++c) {
        view.projection[4 * c + 1] -= .25f * view.projection[4 * c + 3];
    }
    assert(cr_scene_prepare(scene, &in, &view));
    uint32_t cp_hash = cr_scene_info(scene)->mesh_hash;
    in.map = &candidate;
    assert(cr_scene_prepare(scene, &in, &view));
    assert(cr_scene_info(scene)->kind == CR_SCENE_PSF && cr_scene_info(scene)->framed);
    assert(cr_scene_info(scene)->mesh_hash != cp_hash);
    unsigned builds = cr_scene_info(scene)->builds;
    assert(cr_scene_prepare(scene, &in, &view));
    assert(cr_scene_info(scene)->builds == builds);
    const route_path_t *path = cr_scene_route(scene);
    assert(path && path->seg_count > 0);
    for (int i = 0; i < path->seg_count; ++i) {
        assert(path->segs[i].type == RSEG_LINE);
    }
    cr_scene_paint(scene, 0, 0, 1, 0);
    assert(triangles > 0);
    /* The retained scene owns data; it must not retain the caller's pointer. */
    auto saved = candidate;
    std::memset(&candidate, 0, sizeof(candidate));
    assert(cr_scene_route(scene) && cr_scene_info(scene)->kind == CR_SCENE_PSF);
    candidate = saved;
    in.map = nullptr;
    assert(cr_scene_prepare(scene, &in, &view));
    assert(cr_scene_info(scene)->kind == CR_SCENE_ROAD &&
           cr_scene_info(scene)->mesh_hash == cp_hash);
    in.map = &candidate;
    ++candidate.maneuver_generation;
    assert(cr_scene_prepare(scene, &in, &view));
    assert(cr_scene_info(scene)->kind == CR_SCENE_ROAD);
    candidate = saved;
    /* A failed map build must reset all partial commands and rebuild CarPlay. */
    candidate.roads[0].axis.points[0].x = NAN;
    ++candidate.key;
    assert(cr_scene_prepare(scene, &in, &view));
    assert(cr_scene_info(scene)->kind == CR_SCENE_ROAD);
    assert(cr_scene_info(scene)->fallback == CR_SCENE_FALLBACK_GEOMETRY);
    assert(cr_scene_info(scene)->mesh_hash == cp_hash);
    candidate = saved;
    /* Changed phone direction rejects the map before candidate publication. */
    input.maneuver.exit_angle = -90;
    match = cr_map_match(&area.graph, &input);
    assert(match.reason != CR_MAP_MATCHED);
    assert(!cr_stock_psf_scene_build(&area, &match, &source, &candidate));
    assert(!candidate.key);
    cr_stock_psf_area_free(&area);
    fix.latitude_e7 = 850000000;
    assert(!cr_stock_psf_query(reader, &fix, 30, &area));
    /* Query outputs must be freed before reuse, as documented by the reader. */
    cr_scene_destroy(scene);
    cr_stock_original_shutdown();
    cr_stock_psf_close(reader);
    std::puts("Real PSF scene, owner/cache isolation and CarPlay fallback passed");
}
