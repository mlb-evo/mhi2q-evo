/* Real C PSF -> matcher -> selected roads -> retained scene. Phone evidence is
 * controlled/synthetic; no captured drive or head-unit execution is claimed. */
#include "../src/maneuver_render/stock_psf_scene.h"
#include "../src/maneuver_render/scene/scene.h"
#include "../src/maneuver_render/stock_original.h"
#include "../src/maneuver_render/stock_kdk_camera.h"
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
int main(int argc, char **argv) {
    assert(argc == 2);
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
    assert(match.node_id == 0x90957d && match.incoming_edge_id == 0x909524 &&
           match.outgoing_edge_id == 0x909527);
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
