#include "../src/maneuver_render/stock_exit_scene.h"
#include "exit_single_scene_native.h"
#include "exit_lane_transitions_native.h"
#include "exit_side_scenes_native.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static cr_stock_exit_single_scene_t scene;
static void point(cr_stock_kdk_point_t p, const float ref[3], float z) {
    assert(fabsf(p.x - ref[0]) < .001f);
    assert(fabsf(p.y - ref[1]) < .001f);
    assert(fabsf(p.z + z - ref[2]) < .00001f);
}
static void compare(const cr_stock_kdk_t *doc, const native_exit_scene_t *ref) {
    unsigned n = ref->lanes;
    cp_exit_lane_fan_t fan = {0};
    fan.count = n;
    fan.recommended = ref->recommended;
    fan.entrance_origin = ref->entrance;
    fan.outgoing_origin = ref->outgoing;
    memcpy(fan.directions, ref->directions, n * sizeof(fan.directions[0]));
    if (fan.directions[0] == fan.directions[n - 1]) {
        cp_exit_lane_group_t group = {n, ref->recommended, ref->entrance, ref->outgoing};
        assert(
            cr_stock_exit_single_group_compile(doc, fan.directions[0], &group, 328, 153, &scene));
    } else {
        assert(cr_stock_exit_fan_compile(doc, &fan, 328, 153, &scene));
    }
    assert(scene.count == n);
    assert(scene.surface_count == ref->layer_count);
    for (unsigned a = 0; a < ref->arrow_count; ++a) {
        unsigned position = ref->arrows[a].position;
        const cr_stock_exit_route_t *r = &scene.routes[position];
        assert(r->body.count == ref->arrows[a].count);
        for (size_t i = 0; i < r->body.count; ++i) {
            point(r->body.points[i], ref->arrows[a].body[i], 3);
        }
        point(r->tip, ref->arrows[a].tip, 3);
        assert(scene.arrows[position].index_count > 0);
    }
    unsigned matched_batches = 0;
    for (unsigned l = 0; l < ref->layer_count; ++l) {
        unsigned vertices = 0, indices = 0;
        for (unsigned b = 0; b < scene.surface_count; ++b) {
            const cr_stock_exit_surface_t *surface = &scene.surfaces[b];
            if (surface->source != ref->layers[l].source ||
                surface->texture != ref->layers[l].texture) {
                continue;
            }
            const cr_stock_exit_surface_mesh_t *m = &surface->mesh;
            for (unsigned v = 0; v < m->vertex_count; ++v) {
                point(m->positions[v], ref->layers[l].positions[vertices + v], 0);
                assert(m->uv[v][0] == ref->layers[l].uv[vertices + v][0]);
                assert(fabsf(m->uv[v][1] - ref->layers[l].uv[vertices + v][1]) < .0001f);
            }
            for (unsigned i = 0; i < m->index_count; ++i) {
                assert(vertices + m->indices[i] == ref->layers[l].indices[indices + i]);
            }
            vertices += m->vertex_count;
            indices += m->index_count;
            ++matched_batches;
        }
        assert(vertices == ref->layers[l].count);
        assert(indices == ref->layers[l].index_count);
    }
    assert(matched_batches == scene.surface_count);
    cr_stock_kdk_camera_t expected;
    assert(cr_stock_exitview_camera(doc, ref->centers[0], 328, 153, &expected));
    assert(!memcmp(&expected, &scene.camera, sizeof(expected)));
}
/* A shared lane composes two verified native branch geometries at the same
 * physical position. These checks do not claim OEM descriptor preprocessing. */
static void shared_lane(const cr_stock_kdk_t *doc) {
    for (unsigned side = CP_EXIT_SIDE_DIRECTION_FIRST; side <= CP_EXIT_SIDE_DIRECTION_LAST;
         ++side) {
        if (side == CP_EXIT_DIRECTION_STRAIGHT) {
            continue;
        }
        cp_exit_lane_fan_t fan = {0};
        fan.count = fan.recommended = 1;
        fan.directions[0] = CP_EXIT_DIRECTION_STRAIGHT;
        fan.secondary[0] = side;
        fan.selected = side;
        assert(cr_stock_exit_fan_compile(doc, &fan, 328, 153, &scene));
        assert(scene.count == 2 && scene.surface_count == 14);
        for (unsigned c = 0; c < sizeof(native_single_scenes) / sizeof(native_single_scenes[0]);
             ++c) {
            const native_exit_scene_t *ref = &native_single_scenes[c];
            if (ref->lanes != 1 ||
                (ref->direction != side && ref->direction != CP_EXIT_DIRECTION_STRAIGHT)) {
                continue;
            }
            unsigned a = ref->direction == side;
            assert(scene.routes[a].body.count == ref->arrows[0].count);
            for (unsigned i = 0; i < ref->arrows[0].count; ++i) {
                point(scene.routes[a].body.points[i], ref->arrows[0].body[i], 3);
            }
            point(scene.routes[a].tip, ref->arrows[0].tip, 3);
            for (unsigned l = 0; l < ref->layer_count; ++l) {
                unsigned source = ref->layers[l].source;
                if (source >= 3) {
                    source += 2 * (ref->direction == (side < CP_EXIT_DIRECTION_STRAIGHT
                                                          ? CP_EXIT_DIRECTION_STRAIGHT
                                                          : side));
                }
                unsigned found = 0;
                for (unsigned b = 0; b < scene.surface_count; ++b) {
                    const cr_stock_exit_surface_t *surface = &scene.surfaces[b];
                    if (surface->source != source || surface->texture != ref->layers[l].texture) {
                        continue;
                    }
                    const cr_stock_exit_surface_mesh_t *mesh = &surface->mesh;
                    assert(mesh->vertex_count == ref->layers[l].count &&
                           mesh->index_count == ref->layers[l].index_count);
                    for (unsigned v = 0; v < mesh->vertex_count; ++v) {
                        point(mesh->positions[v], ref->layers[l].positions[v], 0);
                        assert(mesh->uv[v][0] == ref->layers[l].uv[v][0]);
                        assert(fabsf(mesh->uv[v][1] - ref->layers[l].uv[v][1]) < .0001f);
                    }
                    assert(!memcmp(mesh->indices, ref->layers[l].indices,
                                   mesh->index_count * sizeof(mesh->indices[0])));
                    ++found;
                }
                assert(found == 1);
            }
        }
        /* The two arrows begin on exactly one physical entrance lane. */
        point(scene.routes[0].body.points[0],
              (float[3]){scene.routes[1].body.points[0].x, scene.routes[1].body.points[0].y,
                         scene.routes[1].body.points[0].z},
              0);
        assert(fabsf(scene.routes[0].tip.x - scene.routes[1].tip.x) > 1);
    }
    cp_exit_lane_fan_t crossing = {0};
    crossing.count = 2;
    crossing.recommended = 1;
    crossing.directions[0] = crossing.directions[1] = CP_EXIT_DIRECTION_STRAIGHT;
    crossing.secondary[0] = crossing.secondary[1] = CP_EXIT_DIRECTION_BIFURCATION_RIGHT;
    assert(!cr_stock_exit_fan_compile(doc, &crossing, 328, 153, &scene));
    assert(!scene.count && !scene.surface_count);
}
int main(void) {
    cr_stock_blob_t blob;
    cr_stock_kdk_t *doc;
    assert(cr_stock_resource_read(
        "local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview",
        "exitviewconfig_210x153.evx", &blob));
    assert(cr_stock_kdk_parse(blob.data, blob.size, &doc));
    for (size_t c = 0; c < sizeof(native_single_scenes) / sizeof(native_single_scenes[0]); ++c) {
        compare(doc, &native_single_scenes[c]);
    }
    for (size_t c = 0; c < sizeof(native_lane_transitions) / sizeof(native_lane_transitions[0]);
         ++c) {
        compare(doc, &native_lane_transitions[c]);
    }
    for (size_t c = 0; c < sizeof(native_side_scenes) / sizeof(native_side_scenes[0]); ++c) {
        compare(doc, &native_side_scenes[c]);
    }
    shared_lane(doc);
    unsigned masks = 0;
    for (unsigned lanes = 1; lanes <= CR_LANE_CAPACITY; ++lanes) {
        for (unsigned mask = 1; mask < (1u << lanes); ++mask) {
            assert(cr_stock_exit_single_compile(doc, CP_EXIT_DIRECTION_STRAIGHT, lanes, mask, 328,
                                                153, &scene));
            assert(scene.count == lanes);
            for (unsigned lane = 0; lane < lanes; ++lane) {
                /* Native stock-profile shaft/tip, independently captured from
                 * the actual caller, unaffected by camera recommendations. */
                assert(fabsf(scene.routes[lane].body.points[scene.routes[lane].body.count - 1].y -
                             138.1883544921875f) < .0001f);
                assert(fabsf(scene.routes[lane].tip.y - 163.59536743164062f) < .0001f);
            }
            ++masks;
        }
    }
    assert(masks == 502);
    cp_exit_lane_group_t widest = {CR_LANE_CAPACITY, (1u << CR_LANE_CAPACITY) - 1, -.5f, .75f};
    assert(cr_stock_exit_single_group_compile(doc, CP_EXIT_DIRECTION_STRAIGHT, &widest, 328, 153,
                                              &scene));
    unsigned max_vertices = 0, max_indices = 0;
    for (unsigned b = 0; b < scene.surface_count; ++b) {
        const cr_stock_exit_surface_mesh_t *mesh = &scene.surfaces[b].mesh;
        if (mesh->vertex_count > max_vertices) {
            max_vertices = mesh->vertex_count;
        }
        if (mesh->index_count > max_indices) {
            max_indices = mesh->index_count;
        }
        for (unsigned i = 0; i < mesh->index_count; ++i) {
            assert(mesh->indices[i] < mesh->vertex_count);
        }
    }
    /* The largest supported group reaches the indexed GPU-array capacities. */
    assert(max_vertices == CR_EXIT_SINGLE_SURFACE_VERTICES);
    assert(max_indices == CR_EXIT_SINGLE_SURFACE_INDICES);
    assert(scene.surface_count == CR_EXIT_SINGLE_BATCHES);
    assert(!cr_stock_exit_single_compile(doc, 0, 1, 1, 328, 153, &scene));
    assert(scene.count == 0 && scene.surface_count == 0);
    cp_exit_lane_group_t invalid = {2, 1, NAN, 0};
    assert(!cr_stock_exit_single_group_compile(doc, CP_EXIT_DIRECTION_STRAIGHT, &invalid, 328, 153,
                                               &scene));
    assert(!scene.count && !scene.surface_count);
    invalid.entrance_origin = 0;
    invalid.outgoing_origin = INFINITY;
    assert(!cr_stock_exit_single_group_compile(doc, CP_EXIT_DIRECTION_STRAIGHT, &invalid, 328, 153,
                                               &scene));
    assert(!scene.count && !scene.surface_count);
    assert(!cr_stock_exit_single_group_compile(doc, CP_EXIT_DIRECTION_STRAIGHT, NULL, 328, 153,
                                               &scene));
    const unsigned invalid_fans[][3] = {{8, 7, 8}, {7, 9, 9}, {6, 7, 8}, {8, 8, 16}};
    for (unsigned i = 0; i < sizeof(invalid_fans) / sizeof(invalid_fans[0]); ++i) {
        cp_exit_lane_fan_t fan = {0};
        fan.count = 3;
        fan.recommended = 1;
        memcpy(fan.directions, invalid_fans[i], sizeof(invalid_fans[i]));
        assert(!cr_stock_exit_fan_compile(doc, &fan, 328, 153, &scene));
        assert(!scene.count && !scene.surface_count);
    }
    cr_stock_kdk_free(doc);
    cr_stock_blob_free(&blob);
    puts("Single ExitView: four shared-lane compositions, 10 constant, 12 shifted and 22 side-exit "
         "native scenes, road/marking "
         "UV/index arrays "
         "and "
         "route-binder inputs and 502 recommendation masks passed");
    return 0;
}
