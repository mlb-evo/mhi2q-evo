#include "../src/maneuver_render/stock_exit_road_scene.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "exit_model_scene_native.h"
/* Fixture slot order (see the generated header). */
enum {
    NATIVE_ROAD,
    NATIVE_TRANSITION,
    NATIVE_GUARD_RAIL,
    NATIVE_BORDER,
    NATIVE_BETWEEN,
    NATIVE_KIND_10,
    NATIVE_RAMP_MARKING,
    NATIVE_TRIANGLE_MARKING,
    NATIVE_HOV
};
static const unsigned native_slot[CR_EXIT_ROAD_SLOTS] = {[CR_EXIT_SLOT_ROAD] = NATIVE_ROAD,
                                                         [CR_EXIT_SLOT_HOV] = NATIVE_HOV,
                                                         [CR_EXIT_SLOT_BETWEEN] = NATIVE_BETWEEN,
                                                         [CR_EXIT_SLOT_KIND_10] = NATIVE_KIND_10,
                                                         [CR_EXIT_SLOT_TRANSITION] =
                                                             NATIVE_TRANSITION,
                                                         [CR_EXIT_SLOT_BORDER] = NATIVE_BORDER};
static cr_stock_exit_road_t road;
static cr_stock_exit_road_meshes_t meshes;
static cp_exit_model_t model;
static int near(float a, float b) {
    return fabsf(a - b) <= 1e-3f * fmaxf(1, fabsf(b));
}
static void load(const native_model_scene_t *ref) {
    memset(&road, 0, sizeof(road));
    road.count = ref->strip_count;
    road.group_count = ref->group_count;
    memcpy(road.groups, ref->groups, sizeof(ref->groups));
    for (unsigned g = 0; g < ref->group_count; ++g) {
        road.group_legs[g] = ref->collections[g].leg;
    }
    for (unsigned i = 0; i < ref->strip_count; ++i) {
        cr_stock_exit_road_strip_t *s = &road.strips[i];
        for (unsigned p = 0; p < 4; ++p) {
            s->curve.p[p] = (cr_stock_kdk_point_t){
                ref->strips[i].curve[p][0], ref->strips[i].curve[p][1], ref->strips[i].curve[p][2]};
        }
        s->depth = ref->strips[i].depth;
        s->edge[0] = ref->strips[i].edges[0];
        s->edge[1] = ref->strips[i].edges[1];
        s->band_count = ref->strips[i].band_count;
        for (unsigned b = 0; b < s->band_count; ++b) {
            s->bands[b] =
                (cr_stock_exit_band_t){ref->strips[i].bands[b].start, ref->strips[i].bands[b].end,
                                       ref->strips[i].bands[b].kind};
        }
    }
}
static void collection(const native_model_scene_t *ref, unsigned index,
                       cr_stock_exit_collection_t *out) {
    memset(out, 0, sizeof(*out));
    out->leg = ref->collections[index].leg;
    out->first_row = ref->collections[index].first_row;
    out->last_row = ref->collections[index].last_row;
    out->axis.count = ref->collections[index].segment_count;
    for (unsigned i = 0; i < out->axis.count; ++i) {
        cr_stock_exit_axis_segment_t *g = &out->axis.segments[i];
        for (unsigned p = 0; p < 4; ++p) {
            g->curve.p[p] = (cr_stock_kdk_point_t){ref->collections[index].segments[i].curve[p][0],
                                                   ref->collections[index].segments[i].curve[p][1],
                                                   ref->collections[index].segments[i].curve[p][2]};
        }
        g->nominal_length = ref->collections[index].segments[i].nominal_length;
        g->depth = ref->collections[index].segments[i].depth;
        g->source_mark = ref->collections[index].segments[i].mark;
        g->stage_begin = ref->collections[index].segments[i].stage_begin;
        g->stage_end = ref->collections[index].segments[i].stage_end;
    }
}
static int same_point(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z);
}
/* Collections from the C model equal the native ones. */
static void axes(const cr_stock_kdk_t *doc, const native_model_scene_t *ref) {
    cr_stock_exit_collection_t built[CR_EXIT_ROAD_GROUP_CAPACITY], c;
    unsigned count;
    assert(cr_stock_exit_road_axes(doc, &model, built, &count));
    if (count != ref->collection_count) {
        fprintf(stderr, "%s: %u/%u collections\n", ref->identifier, count, ref->collection_count);
        assert(0);
    }
    for (unsigned i = 0; i < count; ++i) {
        collection(ref, i, &c);
        if (!(built[i].leg == c.leg && built[i].first_row == c.first_row &&
              built[i].last_row == c.last_row && built[i].axis.count == c.axis.count)) {
            fprintf(stderr, "%s collection %u: leg %u/%u rows %u-%u/%u-%u segments %u/%u\n",
                    ref->identifier, i, built[i].leg, c.leg, built[i].first_row, c.first_row,
                    built[i].last_row, c.last_row, built[i].axis.count, c.axis.count);
            assert(0);
        }
        for (unsigned g = 0; g < c.axis.count; ++g) {
            const cr_stock_exit_axis_segment_t *a = &built[i].axis.segments[g],
                                               *b = &c.axis.segments[g];
            for (unsigned p = 0; p < 4; ++p) {
                if (!same_point(a->curve.p[p], b->curve.p[p])) {
                    fprintf(stderr, "%s collection %u segment %u point %u: %g %g / %g %g\n",
                            ref->identifier, i, g, p, a->curve.p[p].x, a->curve.p[p].y,
                            b->curve.p[p].x, b->curve.p[p].y);
                    assert(0);
                }
            }
            if (!(near(a->nominal_length, b->nominal_length) && a->depth == b->depth &&
                  a->source_mark == b->source_mark && a->stage_begin == b->stage_begin &&
                  a->stage_end == b->stage_end)) {
                fprintf(stderr,
                        "%s collection %u segment %u: length %g/%g depth %u/%u mark %u/%u "
                        "stages %u-%u/%u-%u\n",
                        ref->identifier, i, g, a->nominal_length, b->nominal_length,
                        (unsigned)a->depth, (unsigned)b->depth, (unsigned)a->source_mark,
                        (unsigned)b->source_mark, (unsigned)a->stage_begin,
                        (unsigned)b->stage_begin, (unsigned)a->stage_end, (unsigned)b->stage_end);
                assert(0);
            }
        }
    }
}
/* Strips from the C model of the identifier and the native collections. */
static void produce(const cr_stock_kdk_t *doc, const native_model_scene_t *ref) {
    static cr_stock_exit_road_t built;
    cr_stock_exit_collection_t c;
    assert(cp_exit_model_parse(&model, ref->identifier) == CP_EXIT_MODEL_OK);
    axes(doc, ref);
    memset(&built, 0, sizeof(built));
    for (unsigned i = 0; i < ref->collection_count; ++i) {
        collection(ref, i, &c);
        assert(cr_stock_exit_road_collection(doc, &model.prepared[c.leg], &c, &built));
    }
    assert(built.count == road.count && built.group_count == road.group_count);
    for (unsigned g = 0; g < road.group_count; ++g) {
        assert(built.groups[g] == road.groups[g]);
    }
    for (unsigned i = 0; i < road.count; ++i) {
        const cr_stock_exit_road_strip_t *a = &built.strips[i], *b = &road.strips[i];
        assert(!memcmp(&a->curve, &b->curve, sizeof(a->curve)) && a->depth == b->depth);
        if (a->edge[0] != b->edge[0] || a->edge[1] != b->edge[1] ||
            a->band_count != b->band_count) {
            fprintf(stderr, "%s strip %u: edges %g %g / %g %g, bands %u / %u\n", ref->identifier, i,
                    a->edge[0], a->edge[1], b->edge[0], b->edge[1], a->band_count, b->band_count);
            assert(0);
        }
        for (unsigned k = 0; k < a->band_count; ++k) {
            if (a->bands[k].start != b->bands[k].start || a->bands[k].end != b->bands[k].end ||
                a->bands[k].kind != b->bands[k].kind) {
                fprintf(stderr, "%s strip %u band %u: %g %g %u / %g %g %u\n", ref->identifier, i, k,
                        a->bands[k].start, a->bands[k].end, a->bands[k].kind, b->bands[k].start,
                        b->bands[k].end, b->bands[k].kind);
                assert(0);
            }
        }
    }
    cr_stock_exit_road_t copy = built;
    c.last_row = model.prepared[c.leg].row_count;
    assert(!cr_stock_exit_road_collection(doc, &model.prepared[c.leg], &c, &copy));
    assert(copy.count == built.count && copy.group_count == built.group_count);
}
static unsigned compare_mesh(const native_model_scene_t *ref, unsigned slot,
                             const cr_stock_exit_road_mesh_t *mesh, unsigned n) {
    unsigned vertices = 0;
    {
        if (mesh->vertex_count != ref->meshes[n].vertex_count ||
            mesh->index_count != ref->meshes[n].index_count) {
            fprintf(stderr, "%s slot %u: %u/%u vertices, %u/%u indices\n", ref->identifier, slot,
                    mesh->vertex_count, ref->meshes[n].vertex_count, mesh->index_count,
                    ref->meshes[n].index_count);
            assert(0);
        }
        for (unsigned v = 0; v < mesh->vertex_count; ++v) {
            const float *p = native_model_positions[ref->meshes[n].vertex + v];
            const float *uv = native_model_uvs[ref->meshes[n].vertex + v];
            if (!near(mesh->positions[v].x, p[0]) || !near(mesh->positions[v].y, p[1]) ||
                !near(mesh->positions[v].z, p[2]) || !near(mesh->uv[v][0], uv[0]) ||
                !near(mesh->uv[v][1], uv[1])) {
                fprintf(stderr,
                        "%s slot %u vertex %u: (%g %g %g | %g %g) native (%g %g %g | %g %g)\n",
                        ref->identifier, slot, v, mesh->positions[v].x, mesh->positions[v].y,
                        mesh->positions[v].z, mesh->uv[v][0], mesh->uv[v][1], p[0], p[1], p[2],
                        uv[0], uv[1]);
                assert(0);
            }
        }
        for (unsigned i = 0; i < mesh->index_count; ++i) {
            assert(mesh->indices[i] == native_model_indices[ref->meshes[n].index + i]);
        }
        vertices += mesh->vertex_count;
    }
    return vertices;
}
static unsigned compare(const native_model_scene_t *ref) {
    unsigned vertices = 0;
    for (unsigned slot = 0; slot < CR_EXIT_ROAD_SLOTS; ++slot) {
        vertices += compare_mesh(ref, slot, &meshes.slots[slot], native_slot[slot]);
    }
    return vertices;
}
static cr_stock_exit_markings_t markings;
/* Ramp and triangle markings from the C model and the C collections. */
static unsigned compare_markings(const cr_stock_kdk_t *doc, const native_model_scene_t *ref) {
    cr_stock_exit_collection_t built[CR_EXIT_ROAD_GROUP_CAPACITY];
    unsigned count;
    assert(cr_stock_exit_road_axes(doc, &model, built, &count));
    assert(cr_stock_exit_road_markings(doc, &model, built, count, &markings));
    return compare_mesh(ref, 100, &markings.ramp, NATIVE_RAMP_MARKING) +
           compare_mesh(ref, 101, &markings.triangle, NATIVE_TRIANGLE_MARKING);
}
/* Arrow bodies and tips from the C model and C collections. The native
 * ArrowMesh input carries the body at ArrowHeight. */
static unsigned compare_arrows(const cr_stock_kdk_t *doc, const native_model_scene_t *ref) {
    cr_stock_exit_collection_t built[CR_EXIT_ROAD_GROUP_CAPACITY];
    static cr_stock_exit_arrow_route_t arrows[CR_EXIT_ROAD_ARROW_CAPACITY];
    unsigned count, arrow_count, points = 0;
    assert(cr_stock_exit_road_axes(doc, &model, built, &count));
    assert(cr_stock_exit_road_arrows(doc, &model, built, count, arrows, &arrow_count));
    if (arrow_count != ref->arrow_count) {
        fprintf(stderr, "%s: %u/%u arrows\n", ref->identifier, arrow_count, ref->arrow_count);
        assert(0);
    }
    for (unsigned a = 0; a < arrow_count; ++a) {
        const cr_stock_exit_arrow_route_t *c = &arrows[a];
        if (c->body.count != ref->arrows[a].point_count) {
            fprintf(stderr, "%s arrow %u: %zu/%u points\n", ref->identifier, a, c->body.count,
                    ref->arrows[a].point_count);
            assert(0);
        }
        for (unsigned i = 0; i < c->body.count; ++i) {
            const float *p = native_model_arrow_points[ref->arrows[a].point + i];
            if (!near(c->body.points[i].x, p[0]) || !near(c->body.points[i].y, p[1]) ||
                !near(ref->arrows[a].height, p[2])) {
                fprintf(stderr, "%s arrow %u point %u: %g %g / %g %g %g\n", ref->identifier, a, i,
                        c->body.points[i].x, c->body.points[i].y, p[0], p[1], p[2]);
                assert(0);
            }
        }
        assert(near(c->tip.x, ref->arrows[a].tip[0]) && near(c->tip.y, ref->arrows[a].tip[1]));
        assert(c->head == (int)ref->arrows[a].head);
        points += c->body.count;
    }
    return points;
}
static void compare_centers(const cr_stock_kdk_t *doc, const native_model_scene_t *ref) {
    for (unsigned stage = 0; stage < NATIVE_MODEL_STAGES; ++stage) {
        float center;
        assert(cr_stock_exit_road_center(doc, &model, stage, &center));
        if (!near(center, ref->centers[stage])) {
            fprintf(stderr, "%s stage %u centre %g / %g\n", ref->identifier, stage, center,
                    ref->centers[stage]);
            assert(0);
        }
    }
}
static void same_mesh(const char *id, const cr_stock_exit_road_mesh_t *a,
                      const cr_stock_exit_road_mesh_t *b) {
    assert(a->vertex_count == b->vertex_count && a->index_count == b->index_count);
    assert(!memcmp(a->indices, b->indices, a->index_count * sizeof(a->indices[0])));
    for (unsigned v = 0; v < a->vertex_count; ++v) {
        if (!near(a->positions[v].x, b->positions[v].x) ||
            !near(a->positions[v].y, b->positions[v].y) || !near(a->uv[v][0], b->uv[v][0]) ||
            !near(a->uv[v][1], b->uv[v][1])) {
            fprintf(stderr, "%s scene vertex %u differs\n", id, v);
            assert(0);
        }
    }
}
/* Four lanes into the sharp left direction 2: the body of the innermost arrow
 * folds back inside the bend (its native samples match above), and no arrow
 * mesh is built from it, so the scene is refused whole. */
#define FOLDED_ARROW "80-0203-1213-2223-3233"
/* The renderer's scene from the identifier alone: the meshes emitted from the
 * native strips, the native markings and arrows, and the native still camera.
 * Returns 1 when built. */
static unsigned compare_scene(const cr_stock_kdk_t *doc, const native_model_scene_t *ref) {
    static cr_stock_exit_road_scene_t scene;
    static cr_stock_exit_markings_t markings;
    cr_stock_exit_collection_t built[CR_EXIT_ROAD_GROUP_CAPACITY];
    cr_stock_exit_scene_layer_t layers[CR_EXIT_SCENE_LAYERS];
    cr_stock_kdk_camera_t camera;
    unsigned count;
    if (!strcmp(ref->identifier, FOLDED_ARROW)) {
        assert(!cr_stock_exit_road_scene(doc, ref->identifier, 210, 153, &scene) &&
               !scene.arrow_count && !scene.meshes.slots[CR_EXIT_SLOT_ROAD].vertex_count);
        return 0;
    }
    assert(cr_stock_exit_road_scene(doc, ref->identifier, 210, 153, &scene));
    assert(cr_stock_exit_road_axes(doc, &model, built, &count));
    assert(cr_stock_exit_road_markings(doc, &model, built, count, &markings));
    cr_stock_exit_road_scene_layers(&scene, layers);
    static const struct {
        unsigned slot, texture;
    } slots[] = {{CR_EXIT_SLOT_ROAD, CR_EXIT_TEXTURE_RAMP},
                 {CR_EXIT_SLOT_HOV, CR_EXIT_TEXTURE_HOV_LANE},
                 {CR_EXIT_SLOT_TRANSITION, CR_EXIT_TEXTURE_RAMP},
                 {CR_EXIT_SLOT_BORDER, CR_EXIT_TEXTURE_BORDER},
                 {CR_EXIT_SLOT_BETWEEN, CR_EXIT_TEXTURE_DASH},
                 {CR_EXIT_SLOT_KIND_10, CR_EXIT_TEXTURE_SOLID}};
    for (unsigned l = 0; l < sizeof(slots) / sizeof(slots[0]); ++l) {
        assert(layers[l].mesh == &scene.meshes.slots[slots[l].slot] &&
               layers[l].texture == slots[l].texture);
        same_mesh(ref->identifier, layers[l].mesh, &meshes.slots[slots[l].slot]);
    }
    assert(layers[6].mesh == &scene.markings.ramp &&
           layers[6].texture == CR_EXIT_TEXTURE_DASHRAMP &&
           layers[7].mesh == &scene.markings.triangle &&
           layers[7].texture == CR_EXIT_TEXTURE_TRIANGLE);
    same_mesh(ref->identifier, &scene.markings.ramp, &markings.ramp);
    same_mesh(ref->identifier, &scene.markings.triangle, &markings.triangle);
    assert(scene.arrow_count == ref->arrow_count);
    for (unsigned a = 0; a < scene.arrow_count; ++a) {
        /* A headless route into a linked maneuver ends at its body. */
        const cr_stock_exit_arrow_route_t *route = &scene.routes[a];
        cr_stock_kdk_point_t end =
            route->head ? route->tip : route->body.points[route->body.count - 1];
        assert(scene.arrows[a].vertex_count && scene.arrows[a].color == 0x61b2f0 &&
               near(scene.arrows[a].tip.x, end.x) && near(scene.arrows[a].tip.y, end.y));
        assert(route->head ? scene.arrows[a].top_count > 0 : !scene.arrows[a].top_count);
    }
    /* The native still camera is the configured pose moved along x only. */
    const cr_stock_kdk_entry_t *eye = cr_stock_kdk_find(doc, "CameraPosition");
    const cr_stock_kdk_entry_t *target = cr_stock_kdk_find(doc, "CameraTarget");
    float center;
    assert(eye && target && eye->count == 3 && target->count == 3 && !eye->numbers[0] &&
           !target->numbers[0]);
    assert(cr_stock_exit_road_camera_center(doc, &model, &center));
    if (!near(center, ref->eye[0]) || !near(center, ref->target[0])) {
        fprintf(stderr, "%s camera centre %g / %g\n", ref->identifier, center, ref->eye[0]);
        assert(0);
    }
    for (unsigned i = 1; i < 3; ++i) {
        assert(near(eye->numbers[i], ref->eye[i]) && near(target->numbers[i], ref->target[i]));
    }
    assert(cr_stock_exitview_camera(doc, ref->eye[0], 210, 153, &camera));
    for (unsigned i = 0; i < 16; ++i) {
        assert(near(scene.camera.view_projection[i], camera.view_projection[i]));
    }
    assert(scene.road.fog_start > 0 && scene.road.fog_end > scene.road.fog_start);
    return 1;
}
int main(void) {
    cr_stock_blob_t blob;
    cr_stock_kdk_t *doc;
    unsigned scenes = sizeof(native_model_scenes) / sizeof(native_model_scenes[0]), vertices = 0,
             arrow_points = 0, built_scenes = 0;
    assert(cr_stock_resource_read(
        "local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview",
        "exitviewconfig_210x153.evx", &blob));
    assert(cr_stock_kdk_parse(blob.data, blob.size, &doc));
    for (unsigned i = 0; i < scenes; ++i) {
        load(&native_model_scenes[i]);
        produce(doc, &native_model_scenes[i]);
        assert(cr_stock_exit_road_emit(doc, &road, &meshes));
        vertices += compare(&native_model_scenes[i]);
        vertices += compare_markings(doc, &native_model_scenes[i]);
        arrow_points += compare_arrows(doc, &native_model_scenes[i]);
        compare_centers(doc, &native_model_scenes[i]);
        built_scenes += compare_scene(doc, &native_model_scenes[i]);
    }
    static cr_stock_exit_road_scene_t refused;
    assert(!cr_stock_exit_road_scene(doc, "80-0X03", 210, 153, &refused) && !refused.arrow_count &&
           !refused.meshes.slots[CR_EXIT_SLOT_ROAD].vertex_count);
    assert(!cr_stock_exit_road_scene(doc, "", 210, 153, &refused));
    load(&native_model_scenes[0]);
    road.groups[0] += 1;
    assert(!cr_stock_exit_road_emit(doc, &road, &meshes));
    for (unsigned slot = 0; slot < CR_EXIT_ROAD_SLOTS; ++slot) {
        assert(!meshes.slots[slot].vertex_count && !meshes.slots[slot].index_count);
    }
    cr_stock_kdk_free(doc);
    cr_stock_blob_free(&blob);
    printf("Exit road strips: %u native scenes built from the identifier model and native axis "
           "collections; %u vertices in road, HOV, marking, transition, border, ramp and triangle "
           "slots, %u arrow body points and every stage centre matched "
           "with accumulated texture offsets; %u renderer scenes matched\n",
           scenes, vertices, arrow_points, built_scenes);
    return 0;
}
