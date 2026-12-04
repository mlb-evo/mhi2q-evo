#include "scene_internal.h"
#include "../stock_route_geometry.h"
#include "../stock_road_geometry.h"
#include "../stock_kdk_arrow.h"
#include "../stock_original.h"

static int road_triangle(void *context, const cr_stock_kdk_triangle_t *t) {
    cr_scene_builder_t *b = context;
    float color[] = {((t->color >> 16) & 255) / 255.0f, ((t->color >> 8) & 255) / 255.0f,
                     (t->color & 255) / 255.0f};
    const float v[] = {t->p[0].x, t->p[0].y, t->p[1].x, t->p[1].y, t->p[2].x,
                       t->p[2].y, color[0],  color[1],  color[2],  1};
    cr_scene_emit(b, CR_SCENE_TRIANGLE, v, 10);
    return !b->list->overflow;
}
/* Both geometry sources share one stock extrusion, framing and mesh cache. */
static void frame_route(cr_scene_builder_t *b) {
    float xmin = 1e6f, xmax = -1e6f;
    for (int i = 0; i < b->mesh.vert_count; ++i) {
        const float *v = b->mesh.verts + i * 6;
        if (v[2] >= -.38f || b->mesh.path_dist[i] >= b->path.total_length - .06f) {
            cr_scene_key_point(b, v[0], v[1], v[2]);
            xmin = fminf(xmin, v[0]);
            xmax = fmaxf(xmax, v[0]);
        }
    }
    cr_scene_frame(b, (xmin + xmax) * .5f);
    cr_scene_update_mesh_hash(b);
}
void cr_scene_compile_road(cr_scene_builder_t *b, const maneuver_state_t *m, unsigned road_class) {
    b->entry_road_reach = CR_SCENE_ENTRY_ROAD_REACH;
    b->exit_road_reach = CR_SCENE_EXIT_ROAD_REACH;
    maneuver_build_route(m, &b->path);
    rpath_densify(&b->path);
    b->framing_ok = 1;
    if (m->icon == ICON_NONE) {
        return;
    }
    b->route_elevation = maneuver_builtin_elevation(m);
    rpath_set_elevation(b->route_elevation, b->route_elevation);
    rpath_set_ramp_restart(-1);
    rpath_extrude(&b->path, &b->mesh, CR_SCENE_ARROW_WIDTH, cr_stock_route_base_y(), cr_stock_route_top_y(),
                  0, 1);
    rpath_set_elevation(0, 0);
    if (!b->mesh.valid) {
        b->failed = true;
        return;
    }
    frame_route(b);
    cr_scene_emit(b, CR_SCENE_BEGIN_OUTLINE, NULL, 0);
    const float entry[] = {0, CR_SCENE_ENTRY_END, 0, 1, CR_SCENE_ENTRY_FADE};
    cr_scene_emit(b, CR_SCENE_DIRECTION_FADE, entry, 5);
    if (!cr_stock_road_geometry_styled(m, &b->path, road_class, road_triangle, b)) {
        b->failed = true;
    }
    const float no_fade[] = {0, 0, 0, 1, 0};
    cr_scene_emit(b, CR_SCENE_DIRECTION_FADE, no_fade, 5);
    cr_scene_emit(b, CR_SCENE_END_MASK, NULL, 0);
}

/* Render-thread scratch; no allocations and no file access in scene prepare. */
static cr_stock_kdk_prepared_t psf_prepared;
static cr_stock_kdk_mesh_t psf_mesh;
static cr_stock_kdk_arrow_t psf_arrow;
const char *cr_scene_compile_psf(cr_scene_builder_t *b, const cr_stock_psf_scene_t *map) {
    const cr_stock_kdk_t *doc = cr_stock_original_kdk();
    float units = cr_stock_original_units();
    if (!map || map->count < 3 || map->count > CR_PSF_SCENE_ROADS || units <= 0 || !doc)
        return "input";
    if (!cr_stock_kdk_prepare(doc, map->roads, map->count, &psf_prepared))
        return "road-preparation";
    if (!cr_stock_kdk_build(doc, &psf_prepared, &psf_mesh))
        return "road-mesh";
    if (!cr_stock_kdk_arrow_build(doc, map->roads, map->count, map->entrance, map->exit, &psf_arrow) ||
        psf_arrow.body.count < 2 || psf_arrow.body.count > RPATH_MAX_SEGS - 1)
        return psf_arrow.failure ? psf_arrow.failure : "arrow-path";
    rpath_clear(&b->path);
    for (size_t i = 1; i < psf_arrow.body.count; ++i) {
        const cr_stock_kdk_point_t *a = psf_arrow.body.points + i - 1, *z = a + 1;
        rpath_add_line(&b->path, a->x / units, a->y / units, z->x / units, z->y / units);
    }
    const cr_stock_kdk_point_t *end = psf_arrow.body.points + psf_arrow.body.count - 1;
    rpath_set_arrow(&b->path, end->x / units, end->y / units,
                    atan2f(psf_arrow.tip.y - end->y, psf_arrow.tip.x - end->x));
    rpath_densify(&b->path);
    rpath_set_elevation(0, 0);
    rpath_set_ramp_restart(-1);
    rpath_extrude(&b->path, &b->mesh, CR_SCENE_ARROW_WIDTH, cr_stock_route_base_y(), cr_stock_route_top_y(),
                  0, 1);
    if (!b->mesh.valid)
        return "arrow-mesh";
    frame_route(b);
    if (b->failed || !b->framing_ok)
        return "framing";
    cr_scene_emit(b, CR_SCENE_BEGIN_OUTLINE, NULL, 0);
    const float entry[] = {0, CR_SCENE_ENTRY_END, 0, 1, CR_SCENE_ENTRY_FADE};
    cr_scene_emit(b, CR_SCENE_DIRECTION_FADE, entry, 5);
    const cr_stock_kdk_point_t *start = psf_arrow.body.points;
    float sx = start[1].x - start[0].x, sy = start[1].y - start[0].y;
    float ex = psf_arrow.tip.x - end->x, ey = psf_arrow.tip.y - end->y;
    float sl = hypotf(sx, sy), el = hypotf(ex, ey);
    if (sl <= 0 || el <= 0)
        return "route-tangent";
    /* Conservative pavement reach along each route tangent, from real mesh
     * vertices. Includes borders/side approaches; no schematic PSF spacing. */
    for (size_t i = 0; i < psf_mesh.count; ++i)
        for (size_t j = 0; j < 3; ++j) {
            const cr_stock_kdk_point_t *p = psf_mesh.triangles[i].p + j;
            b->entry_road_reach =
                fmaxf(b->entry_road_reach, ((start->x - p->x) * sx + (start->y - p->y) * sy) / (sl * units));
            b->exit_road_reach =
                fmaxf(b->exit_road_reach, ((p->x - end->x) * ex + (p->y - end->y) * ey) / (el * units));
        }
    for (size_t i = 0; i < psf_mesh.count; ++i) {
        cr_stock_kdk_triangle_t triangle = psf_mesh.triangles[i];
        for (size_t j = 0; j < 3; ++j) {
            triangle.p[j].x /= units;
            triangle.p[j].y /= units;
        }
        if (!road_triangle(b, &triangle))
            return "display-capacity";
    }
    const float no_fade[] = {0, 0, 0, 1, 0};
    cr_scene_emit(b, CR_SCENE_DIRECTION_FADE, no_fade, 5);
    cr_scene_emit(b, CR_SCENE_END_MASK, NULL, 0);
    return b->list->overflow ? "display-capacity" : NULL;
}
