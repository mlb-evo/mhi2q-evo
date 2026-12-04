/* CPU integration: actual maneuver paths, native-profile meshes and pavement.
 * Includes half-degree BAP bins, clipped animation windows and chained routes. */
#include "../src/maneuver_render/maneuver.h"
#include "../src/maneuver_render/stock_kdk_arrow.h"
#include "../src/maneuver_render/stock_route_geometry.h"
#include "../src/maneuver_render/stock_road_geometry.h"
#include "../src/maneuver_render/stock_original.h"
#include "../src/carplay_manager/navigation/view_selection.h"
#include "../src/common/navigation/nav_context.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
static route_path_t path, second, combined;
static route_mesh_t mesh;
static cr_stock_kdk_arrow_t shaft;
static float furthest_y;
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 0;
}
int cp_log_puts(const char *text) {
    (void)text;
    return 0;
}
static int pavement(void *context, const cr_stock_kdk_triangle_t *t) {
    unsigned *count = context;
    unsigned i;
    float area = (t->p[1].x - t->p[0].x) * (t->p[2].y - t->p[0].y) -
                 (t->p[1].y - t->p[0].y) * (t->p[2].x - t->p[0].x);
    assert(isfinite(area) && area >= -1e-6f);
    for (i = 0; i < 3; ++i) {
        furthest_y = fmaxf(furthest_y, t->p[i].y);
        assert(isfinite(t->p[i].x) && isfinite(t->p[i].y) && t->p[i].z == 0);
    }
    ++*count;
    return 1;
}
static void valid_mesh(void) {
    int i, j;
    assert(mesh.valid && mesh.vert_count > 0 && mesh.vert_count <= RMESH_MAX_VERTS);
    assert(mesh.vert_count % 3 == 0);
    for (i = 0; i < mesh.vert_count; ++i) {
        const float *v = mesh.verts + i * 6;
        float n = v[3] * v[3] + v[4] * v[4] + v[5] * v[5];
        for (j = 0; j < 6; ++j) {
            assert(isfinite(v[j]));
        }
        assert(fabsf(n - 1) < 1e-4f);
        assert(isfinite(mesh.path_dist[i]));
        assert(mesh.coverage[i] >= 0 && mesh.coverage[i] <= 1);
    }
}
static float mesh_half_width(void) {
    float width = 0;
    for (int i = 0; i < mesh.vert_count; ++i) {
        width = fmaxf(width, fabsf(mesh.verts[6 * i]));
    }
    return width;
}
static void scaled_windows(void) {
    rpath_clear(&path);
    rpath_add_line(&path, 0, 0, 0, 1);
    rpath_densify(&path);
    rpath_clear(&second);
    second.arrow_scale = 1.5f;
    rpath_add_line(&second, 0, 1, 0, 2);
    combined = path;
    rpath_xform_append(&combined, &second, 0, 0, 1, 0, 0);
    rpath_densify(&combined);
    assert(fabsf(combined.appended_arrow_distance - 1) < 1e-6f);
    assert(rpath_arrow_scale_at(&combined, .9f) == 1);
    assert(rpath_arrow_scale_at(&combined, 1.1f) == 1.5f);
    float base = cr_stock_route_base_y(), top = cr_stock_route_top_y();
    assert(cr_stock_route_mesh(&combined, &mesh, base, top, 0, .4f, 1, 1, 1, 0, 0, -1));
    float narrow = mesh_half_width();
    assert(cr_stock_route_mesh(&combined, &mesh, base, top, .6f, 1, 1, 1, 1, 0, 0, -1));
    assert(fabsf(mesh_half_width() / narrow - 1.5f) < 1e-5f);
    assert(cr_stock_route_mesh(&combined, &mesh, base, top, 0, .4f, 1, 1, 0, 0, 0, -1));
    narrow = mesh_half_width();
    assert(cr_stock_route_mesh(&combined, &mesh, base, top, .6f, 1, 1, 1, 0, 0, 0, -1));
    assert(fabsf(mesh_half_width() / narrow - 1.5f) < 1e-5f);
}
static void manager_turn_continuation(void) {
    static cp_scene_decision_t source, decoded;
    static unsigned char wire[CP_SCENE_MAX_BYTES];
    source.active = 1;
    source.route = 1;
    source.maneuver = 2;
    source.view = CP_VIEW_KDK;
    source.available_views = CP_VIEW_AVAILABLE(CP_VIEW_KDK);
    source.lanes.count = 2;
    source.lanes.showing = source.lanes.complete = 1;
    for (unsigned i = 0; i < 2; ++i) {
        source.lanes.lanes[i].position = i;
        source.lanes.lanes[i].status = i ? CR_LANE_POSSIBLE : CR_LANE_RECOMMENDED;
        source.lanes.lanes[i].primary = i ? 0 : -90;
        source.lanes.lanes[i].angle_count = 1;
        source.lanes.lanes[i].angles[0] = source.lanes.lanes[i].primary;
    }
    assert(cp_guidance_resolve_diagram(-90, NULL, 0, &source.lanes, &source.diagram));
    size_t bytes = cp_scene_encode(&source, wire, sizeof(wire));
    assert(bytes && cp_scene_decode(wire, bytes, &decoded));
    cr_nav_context_t context = {0};
    context.diagram = decoded.diagram;
    maneuver_state_t raw = {0};
    raw.icon = ICON_TURN;
    raw.exit_angle = -90;
    unsigned triangles = 0;
    maneuver_build_route(&raw, &path);
    rpath_densify(&path);
    furthest_y = -INFINITY;
    assert(cr_stock_road_geometry(&raw, &path, pavement, &triangles));
    float previous = furthest_y;
    maneuver_state_t resolved = cr_nav_context_maneuver(&context, &raw);
    maneuver_build_route(&resolved, &path);
    rpath_densify(&path);
    furthest_y = -INFINITY;
    triangles = 0;
    assert(cr_stock_road_geometry(&resolved, &path, pavement, &triangles) && triangles);
    /* Pavement callbacks are in normalized scene units (native scale removed). */
    assert(previous < .1f && furthest_y > 1.f);
    assert(resolved.exit_angle == -90 && raw.junction_angle_count == 0);
}
int main(void) {
    scaled_windows();
    manager_turn_continuation();
    const float windows[][2] = {{0, 1}, {0, .01f}, {0, .25f}, {.25f, .75f}, {.9f, 1}};
    unsigned cases = 0, networks = 0;
    int icon, side, bin, w;
    float base = cr_stock_route_base_y(), top = cr_stock_route_top_y();
    for (icon = ICON_APPROACH; icon < ICON_COUNT; ++icon) {
        for (side = 0; side < 2; ++side) {
            for (bin = -360; bin <= 360; ++bin) {
                maneuver_state_t m = {0};
                unsigned triangles = 0;
                m.icon = icon;
                m.exit_angle = bin * .5f;
                m.driving_side = side;
                m.direction = side ? 1 : -1;
                m.bap_geometry = 1;
                maneuver_build_route(&m, &path);
                {
                    maneuver_exit_t exit = maneuver_get_exit(&m);
                    assert(fabsf(exit.x - path.arrow_x) < 1e-6f);
                    assert(fabsf(exit.y - path.arrow_y) < 1e-6f);
                    assert(fabsf(exit.heading - path.arrow_angle) < 1e-6f);
                }
                rpath_densify(&path);
                assert(cr_stock_road_geometry(&m, &path, pavement, &triangles) && triangles);
                ++networks;
                for (w = 0; w < 5; ++w) {
                    if (!cr_stock_route_mesh(&path, &mesh, base, top, windows[w][0], windows[w][1],
                                             1, 1, 1, 0, 0, -1)) {
                        printf("{\"icon\":%d,\"side\":%d,\"angle\":%g,\"window\":%d}\n", icon, side,
                               m.exit_angle, w);
                        fflush(stdout);
                        return 1;
                    }
                    valid_mesh();
                    ++cases;
                }
            }
        }
    }
    /* Headless windows and both elevation ramps. */
    for (icon = ICON_APPROACH; icon < ICON_COUNT; ++icon) {
        for (side = 0; side < 2; ++side) {
            maneuver_state_t m = {0};
            m.icon = icon;
            m.exit_angle = 135;
            m.driving_side = side;
            m.direction = side ? 1 : -1;
            maneuver_build_route(&m, &path);
            rpath_densify(&path);
            for (w = 0; w < 4; ++w) {
                assert(cr_stock_route_mesh(&path, &mesh, base, top, 0, 1, w & 1, (w >> 1) & 1, 1,
                                           .08f, .12f, path.total_length * .6f));
                valid_mesh();
                ++cases;
            }
            assert(cr_stock_route_mesh(&path, &mesh, base, top, .1f, .9f, 0, 0, 0, .08f, 0, -1));
            valid_mesh();
            ++cases;
        }
    }
    /* Chained family pairs exercise sweep tags when axes cross or return. */
    for (icon = ICON_APPROACH; icon < ICON_COUNT; ++icon) {
        for (bin = ICON_APPROACH; bin < ICON_COUNT; ++bin) {
            maneuver_state_t a = {0}, b = {0};
            float rotation;
            a.icon = icon;
            a.exit_angle = 179;
            a.direction = -1;
            b.icon = bin;
            b.exit_angle = -179;
            b.direction = 1;
            maneuver_build_route(&a, &path);
            maneuver_build_route(&b, &second);
            rotation = path.arrow_angle - 1.5707963267948966f;
            combined = path;
            /* Place the next path start at the previous path end. */
            {
                float c = cosf(rotation), s = sinf(rotation);
                const route_seg_t *start = &second.segs[0];
                float sx = start->type == RSEG_LINE
                               ? start->x0
                               : start->cx + start->radius * cosf(start->start_rad);
                float sy = start->type == RSEG_LINE
                               ? start->y0
                               : start->cy + start->radius * sinf(start->start_rad);
                rpath_xform_append(&combined, &second, path.arrow_x - c * sx + s * sy,
                                   path.arrow_y - s * sx - c * sy, c, s, rotation);
            }
            rpath_densify(&combined);
            assert(cr_stock_route_mesh(&combined, &mesh, base, top, 0, 1, 1, 1, 1, 0, 0, -1));
            valid_mesh();
            ++cases;
        }
    }
    /* Independently check the extended headless profile's face winding,
     * including rear/front caps; the underside is intentionally open. */
    {
        cr_stock_kdk_path_t line = {0};
        size_t i;
        line.count = 2;
        line.points[1].y = 100;
        assert(cr_stock_kdk_shaft_from_body(cr_stock_original_kdk(), 1, &line, &shaft));
        for (i = 0; i < shaft.index_count; i += 3) {
            cr_stock_kdk_point_t a = shaft.vertices[shaft.indices[i]],
                                 b = shaft.vertices[shaft.indices[i + 1]],
                                 c = shaft.vertices[shaft.indices[i + 2]];
            cr_stock_kdk_point_t n = {0};
            float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
            float vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            unsigned j;
            for (j = 0; j < 3; ++j) {
                cr_stock_kdk_point_t q = shaft.normals[shaft.indices[i + j]];
                n.x += q.x;
                n.y += q.y;
                n.z += q.z;
            }
            assert((uy * vz - uz * vy) * n.x + (uz * vx - ux * vz) * n.y +
                       (ux * vy - uy * vx) * n.z >=
                   0);
        }
    }
    assert(!cr_stock_route_mesh(&path, NULL, base, top, 0, 1, 1, 1, 1, 0, 0, -1));
    cr_stock_original_shutdown();
    printf("%u meshes and %u road networks passed\n", cases, networks);
    return 0;
}
