#include "../src/maneuver_render/stock_exit_scene.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
typedef struct {
    unsigned lanes, edge, opening, direction;
    float centers[5], positions[8][2];
    struct {
        unsigned position, count;
        float body[128][3], tip[3];
    } arrows[8];
    unsigned layer_count;
    struct {
        unsigned source, kind, count, index_count;
        float positions[306][3], uv[306][2];
        unsigned short indices[864];
    } layers[25];
} native_lane_taper_t;
#include "exit_lane_tapers_native.h"
static cr_stock_exit_single_scene_t scene;
static void point(cr_stock_kdk_point_t p, const float ref[3], float z) {
    assert(fabsf(p.x - ref[0]) < .001f);
    assert(fabsf(p.y - ref[1]) < .001f);
    assert(fabsf(p.z + z - ref[2]) < .00001f);
}
static void compare(const cr_stock_kdk_t *doc, const native_lane_taper_t *ref) {
    cp_exit_lane_layout_t layout = {0};
    layout.count = ref->lanes;
    layout.recommended = (1u << ref->lanes) - 1;
    layout.direction = ref->direction;
    for (unsigned i = 0; i < layout.count; ++i) {
        layout.entrance[i] = ref->positions[i][0];
        layout.outgoing[i] = ref->positions[i][1];
    }
    unsigned edge = ref->edge == 1 ? layout.count - 1 : 0, neighbor = edge ? edge - 1 : 1;
    if (ref->opening) {
        layout.entrance_width[edge] = ref->edge;

    } else {
        layout.outgoing_width[edge] = ref->edge;
    }
    unsigned folded = 0;
    for (unsigned l = 0; l < ref->layer_count; ++l) {
        for (unsigned i = 0; i < ref->layers[l].index_count; i += 3) {
            const float *a = ref->layers[l].positions[ref->layers[l].indices[i]];
            const float *b = ref->layers[l].positions[ref->layers[l].indices[i + 1]];
            const float *c = ref->layers[l].positions[ref->layers[l].indices[i + 2]];
            double cross = ((double)b[0] - a[0]) * ((double)c[1] - a[1]) -
                           ((double)b[1] - a[1]) * ((double)c[0] - a[0]);
            folded += cross < 0;
        }
    }
    int compiled = cr_stock_exit_lane_layout_compile(doc, &layout, 328, 153, &scene);
    if (folded) {
        assert(!compiled && !scene.count && !scene.surface_count);
        return;
    }
    assert(compiled);
    assert(scene.count == ref->lanes);
    cr_stock_kdk_camera_t expected;
    assert(cr_stock_exitview_camera(doc, ref->centers[0], 328, 153, &expected));
    assert(!memcmp(&expected, &scene.camera, sizeof(expected)));
    for (unsigned a = 0; a < ref->lanes; ++a) {
        const cr_stock_exit_route_t *route = &scene.routes[ref->arrows[a].position];
        assert(route->body.count == ref->arrows[a].count);
        for (unsigned p = 0; p < route->body.count; ++p) {
            point(route->body.points[p], ref->arrows[a].body[p], 3);
        }
        point(route->tip, ref->arrows[a].tip, 3);
    }
    for (unsigned s = 0; s < scene.surface_count; ++s) {
        const cr_stock_exit_surface_t *surface = &scene.surfaces[s];
        unsigned vertices = 0, indices = 0;
        for (unsigned l = 0; l < ref->layer_count; ++l) {
            unsigned texture = ref->layers[l].kind == 11  ? CR_EXIT_BORDER
                               : ref->layers[l].kind == 7 ? CR_EXIT_DASH
                                                          : CR_EXIT_ROAD;
            if (ref->layers[l].source != surface->source || texture != surface->texture) {
                continue;
            }
            for (unsigned v = 0; v < ref->layers[l].count; ++v) {
                point(surface->mesh.positions[vertices + v], ref->layers[l].positions[v], 0);
                assert(fabsf(surface->mesh.uv[vertices + v][0] - ref->layers[l].uv[v][0]) < .0001f);
                assert(fabsf(surface->mesh.uv[vertices + v][1] - ref->layers[l].uv[v][1]) < .0001f);
            }
            for (unsigned i = 0; i < ref->layers[l].index_count; ++i) {
                assert(surface->mesh.indices[indices + i] == vertices + ref->layers[l].indices[i]);
            }
            vertices += ref->layers[l].count;
            indices += ref->layers[l].index_count;
        }
        assert(vertices == surface->mesh.vertex_count && indices == surface->mesh.index_count);
    }
    for (unsigned l = 0; l < ref->layer_count; ++l) {
        unsigned texture = ref->layers[l].kind == 11  ? CR_EXIT_BORDER
                           : ref->layers[l].kind == 7 ? CR_EXIT_DASH
                                                      : CR_EXIT_ROAD;
        unsigned found = 0;
        for (unsigned s = 0; s < scene.surface_count; ++s) {
            found += scene.surfaces[s].source == ref->layers[l].source &&
                     scene.surfaces[s].texture == texture;
        }
        assert(found == 1);
    }
    layout.entrance_width[neighbor] = 1;
    assert(!cr_stock_exit_lane_layout_compile(doc, &layout, 328, 153, &scene));
    assert(!scene.count && !scene.surface_count);
}
int main(void) {
    cr_stock_blob_t blob;
    cr_stock_kdk_t *doc;
    assert(cr_stock_resource_read(
        "local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview",
        "exitviewconfig_210x153.evx", &blob));
    assert(cr_stock_kdk_parse(blob.data, blob.size, &doc));
    for (unsigned i = 0; i < sizeof(native_wide_offsets) / sizeof(native_wide_offsets[0]); ++i) {
        cr_stock_exit_curve_t source, offset;
        for (unsigned p = 0; p < 4; ++p) {
            source.p[p] = (cr_stock_kdk_point_t){native_wide_offsets[i].source[p][0],
                                                 native_wide_offsets[i].source[p][1],
                                                 native_wide_offsets[i].source[p][2]};
        }
        assert(cr_stock_exit_curve_offset(&source, native_wide_offsets[i].start,
                                          native_wide_offsets[i].end, &offset));
        for (unsigned p = 0; p < 4; ++p) {
            point(offset.p[p], native_wide_offsets[i].result[p], 0);
        }
    }
    for (unsigned i = 0; i < sizeof(native_lane_tapers) / sizeof(native_lane_tapers[0]); ++i) {
        compare(doc, &native_lane_tapers[i]);
    }
    cr_stock_kdk_free(doc);
    cr_stock_blob_free(&blob);
    puts("Exit lane layouts: 60 native wide offsets and 37 edge opening/closing scenes matched "
         "(four through identifier preparation); "
         "three independently folded native meshes declined; camera, surfaces/UV/indices and route "
         "binders passed");
    return 0;
}
