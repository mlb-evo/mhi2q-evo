#include "stock_road_geometry.h"
#include "stock_original.h"
#include <math.h>
#include <string.h>
enum { CIRCLE_SEGMENTS = 120, NETWORK_PATHS = CR_STOCK_KDK_MAX_ROADS + 3 };
static const float geometry_pi = 3.14159265358979323846f;
static cr_stock_kdk_road_t rays[CR_STOCK_KDK_MAX_ROADS];
static cr_stock_kdk_prepared_t prepared;
static cr_stock_kdk_mesh_t mesh;
static cr_stock_kdk_path_t paths[NETWORK_PATHS], sides[4];
static float angles[CR_STOCK_KDK_MAX_ROADS];
static int ring_path[NETWORK_PATHS];
static uint32_t surface_color, border_color;
static size_t path_count, ray_count;
static float units;
static unsigned selected_road_class;
static const cr_stock_kdk_t *doc;
static int send_mesh(cr_stock_road_triangle_fn emit, void *context, int borders) {
    size_t i;
    for (i = 0; i < mesh.count; ++i) {
        cr_stock_kdk_triangle_t t = mesh.triangles[i];
        size_t j;
        if ((t.color == border_color) != borders && surface_color != border_color) {
            continue;
        }
        for (j = 0; j < 3; ++j) {
            t.p[j].x /= units;
            t.p[j].y /= units;
        }
        if (!emit(context, &t)) {
            return 0;
        }
    }
    return 1;
}
static int add_ray(float angle, float reach) {
    size_t i;
    while (angle > geometry_pi) {
        angle -= 2 * geometry_pi;
    }
    while (angle <= -geometry_pi) {
        angle += 2 * geometry_pi;
    }
    for (i = 0; i < ray_count; ++i) {
        float d = fabsf(angle - angles[i]);
        if (d > geometry_pi) {
            d = 2 * geometry_pi - d;
        }
        if (d < 1e-5f) {
            return 1;
        }
    }
    if (ray_count == CR_STOCK_KDK_MAX_ROADS) {
        return 0;
    }
    angles[ray_count] = angle;
    rays[ray_count].road_class = selected_road_class;
    rays[ray_count].lane_count = 1;
    rays[ray_count].axis.count = 2;
    rays[ray_count].axis.points[0] = (cr_stock_kdk_point_t){0, 0, 0};
    rays[ray_count].axis.points[1] =
        (cr_stock_kdk_point_t){reach * cosf(angle), reach * sinf(angle), 0};
    ++ray_count;
    return 1;
}
static int add_route(const route_path_t *route) {
    cr_stock_kdk_path_t *p;
    size_t i, stride;
    if (path_count == NETWORK_PATHS || route->pt_count < 2) {
        return 0;
    }
    p = &paths[path_count++];
    p->count = 0;
    stride =
        ((size_t)route->pt_count - 2 + CR_STOCK_KDK_MAX_POINTS - 3) / (CR_STOCK_KDK_MAX_POINTS - 2);
    if (stride < 1) {
        stride = 1;
    }
    for (i = 0; i < (size_t)route->pt_count; ++i) {
        if (i == 0 || i + 1 == (size_t)route->pt_count || (i - 1) % stride == 0) {
            p->points[p->count++] =
                (cr_stock_kdk_point_t){route->px[i] * units, route->py[i] * units, 0};
        }
    }
    /* Extend the hidden approach and the outgoing street past the arrow head. */
    {
        cr_stock_kdk_point_t *a = &p->points[0], b = p->points[1], *z = &p->points[p->count - 1],
                             y = p->points[p->count - 2];
        float dx = b.x - a->x, dy = b.y - a->y, len = sqrtf(dx * dx + dy * dy);
        if (len <= 0) {
            return 0;
        }
        a->x -= units * .85f * dx / len;
        a->y -= units * .85f * dy / len;
        dx = z->x - y.x;
        dy = z->y - y.y;
        len = sqrtf(dx * dx + dy * dy);
        if (len <= 0) {
            return 0;
        }
        z->x += units * .7f * dx / len;
        z->y += units * .7f * dy / len;
    }
    return 1;
}
static int add_line(float x0, float y0, float x1, float y1) {
    cr_stock_kdk_path_t *p;
    if (path_count == NETWORK_PATHS) {
        return 0;
    }
    p = &paths[path_count++];
    p->count = 2;
    p->points[0] = (cr_stock_kdk_point_t){x0 * units, y0 * units, 0};
    p->points[1] = (cr_stock_kdk_point_t){x1 * units, y1 * units, 0};
    return 1;
}
static int stroke(size_t index, cr_stock_road_triangle_fn emit, void *context, int borders) {
    cr_stock_kdk_path_t *p = &paths[index];
    float surface, outer;
    size_t side;
    if (!cr_stock_kdk_width(doc, selected_road_class, 1, &surface, &outer)) {
        return 0;
    }
    for (side = 0; side < 4; ++side) {
        float offset = (side < 2 ? surface : outer) * .5f * (side % 2 ? 1 : -1);
        if (!cr_stock_kdk_offset(p, offset, &sides[side])) {
            return 0;
        }
        if (ring_path[index]) {
            memmove(sides[side].points, sides[side].points + 1,
                    (sides[side].count - 2) * sizeof(sides[side].points[0]));
            sides[side].count -= 2;
        }
    }
    if (borders) {
        if (!cr_stock_kdk_strip(&sides[2], &sides[0], border_color, &mesh) ||
            !send_mesh(emit, context, 1)) {
            return 0;
        }
        if (!cr_stock_kdk_strip(&sides[1], &sides[3], border_color, &mesh) ||
            !send_mesh(emit, context, 1)) {
            return 0;
        }
    } else if (!cr_stock_kdk_strip(&sides[0], &sides[1], surface_color, &mesh) ||
               !send_mesh(emit, context, 0)) {
        return 0;
    }
    return 1;
}
int cr_stock_road_geometry(const maneuver_state_t *m, const route_path_t *route,
                           cr_stock_road_triangle_fn emit, void *context) {
    return cr_stock_road_geometry_styled(m, route, CR_STOCK_ROAD_DEFAULT_CLASS, emit, context);
}
int cr_stock_road_geometry_styled(const maneuver_state_t *m, const route_path_t *route,
                                  unsigned road_class, cr_stock_road_triangle_fn emit,
                                  void *context) {
    if (road_class >= CR_STOCK_KDK_ROAD_CLASSES ||
        (road_class != CR_STOCK_ROAD_DEFAULT_CLASS && !cr_stock_road_is_straight(m))) {
        return 0;
    }
    selected_road_class = road_class;
    const cr_stock_kdk_entry_t *surface, *border;
    float reach;
    size_t i, pass;
    if (!m || !route || !emit || m->icon < ICON_NONE || m->icon >= ICON_COUNT ||
        m->junction_angle_count < 0 || m->junction_angle_count > MAX_JUNCTION_ANGLES ||
        !isfinite(m->exit_angle) || route->seg_count < 0 || route->seg_count > RPATH_MAX_SEGS ||
        route->pt_count < 0 || route->pt_count > RPATH_MAX_PTS) {
        return 0;
    }
    for (i = 0; i < (size_t)m->junction_angle_count; ++i) {
        if (!isfinite(m->junction_angles[i])) {
            return 0;
        }
    }
    if (m->icon == ICON_NONE) {
        return 1;
    }
    doc = cr_stock_original_kdk();
    units = cr_stock_original_units();
    surface = cr_stock_kdk_find(doc, "RoadColor");
    border = cr_stock_kdk_find(doc, "BorderMarkingColor");
    if (!doc || units <= 0 || !surface || !border || surface->type != CR_STOCK_COLOR_ARRAY ||
        border->type != CR_STOCK_COLOR_ARRAY || surface->count != CR_STOCK_KDK_ROAD_CLASSES ||
        border->count != CR_STOCK_KDK_ROAD_CLASSES || route->pt_count < 2) {
        return 0;
    }
    surface_color = surface->colors[selected_road_class];
    border_color = border->colors[selected_road_class];
    path_count = ray_count = 0;
    memset(ring_path, 0, sizeof(ring_path));
    reach = 1.4f * units;
    if (m->icon == ICON_TURN || m->icon == ICON_APPROACH) {
        float selected = m->icon == ICON_APPROACH ? 0 : m->exit_angle;
        if (!add_ray(-geometry_pi * .5f, reach) ||
            !add_ray(geometry_pi * .5f - selected * geometry_pi / 180, reach)) {
            return 0;
        }
        for (i = 0; i < (size_t)m->junction_angle_count; ++i) {
            if (!add_ray(geometry_pi * .5f - m->junction_angles[i] * geometry_pi / 180, reach)) {
                return 0;
            }
        }
        if (ray_count >= 2 && cr_stock_kdk_prepare(doc, rays, ray_count, &prepared) &&
            cr_stock_kdk_build(doc, &prepared, &mesh)) {
            return send_mesh(emit, context, 1) && send_mesh(emit, context, 0);
        }
        /* Incomplete CarPlay junction topology may leave a large angular gap.
         * Compose the same KDK sweeps instead of using a retired road mesh. */
        for (i = 0; i < ray_count; ++i) {
            paths[path_count++] = rays[i].axis;
        }
        if (!add_route(route)) {
            return 0;
        }
    } else if (m->icon == ICON_ROUNDABOUT || m->icon == ICON_ROUNDABOUT_EXIT) {
        const route_seg_t *ring = NULL;
        float radius = 0, cx = 0, cy = 0, outer;
        for (i = 0; i < (size_t)route->seg_count; ++i) {
            if (route->segs[i].type == RSEG_ARC && route->segs[i].radius > radius) {
                ring = &route->segs[i];
                radius = ring->radius;
            }
        }
        if (!ring || CIRCLE_SEGMENTS + 3 > CR_STOCK_KDK_MAX_POINTS) {
            return 0;
        }
        cx = ring->cx;
        cy = ring->cy;
        paths[0].count = CIRCLE_SEGMENTS + 3;
        ring_path[0] = 1;
        path_count = 1;
        for (i = 0; i < CIRCLE_SEGMENTS + 3; ++i) {
            float a = 2 * geometry_pi * ((float)i - 1) / CIRCLE_SEGMENTS;
            paths[0].points[i] = (cr_stock_kdk_point_t){(cx + radius * cosf(a)) * units,
                                                        (cy + radius * sinf(a)) * units, 0};
        }
        paths[0].points[CIRCLE_SEGMENTS] = paths[0].points[0];
        paths[0].points[CIRCLE_SEGMENTS + 1] = paths[0].points[1];
        paths[0].points[CIRCLE_SEGMENTS + 2] = paths[0].points[2];
        if (!cr_stock_kdk_width(doc, selected_road_class, 1, &radius, &outer)) {
            return 0;
        }
        radius = ring->radius - outer * .5f / units;
        if (radius <= 0 || !add_ray(-geometry_pi * .5f, reach) ||
            !add_ray(route->arrow_angle, reach)) {
            return 0;
        }
        for (i = 0; i < (size_t)m->junction_angle_count; ++i) {
            if (!add_ray(geometry_pi * .5f - m->junction_angles[i] * geometry_pi / 180, reach)) {
                return 0;
            }
        }
        for (i = 0; i < ray_count; ++i) {
            float dx = cosf(angles[i]), dy = sinf(angles[i]);
            if (!add_line(cx + radius * dx, cy + radius * dy, cx + 1.4f * dx, cy + 1.4f * dy)) {
                return 0;
            }
        }
    } else {
        if (!add_route(route)) {
            return 0;
        }
        if (m->icon == ICON_EXIT || m->icon == ICON_MERGE) {
            if (!add_line(0, -1.4f, 0, 1.4f)) {
                return 0;
            }
        }
    }
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < path_count; ++i) {
            if (!stroke(i, emit, context, pass == 0)) {
                return 0;
            }
        }
    }
    return 1;
}
