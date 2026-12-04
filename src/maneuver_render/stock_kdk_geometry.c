#include "stock_kdk_geometry.h"
#include <math.h>
#include <string.h>

static const float stock_inter_lane_gap = 0.5f;
static int finite_point(cr_stock_kdk_point_t p) {
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
}
static float distance(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    float dx = b.x - a.x, dy = b.y - a.y;
    volatile float yy = dy * dy, xx = dx * dx;
    return sqrtf(yy + xx);
}
static float squared_distance(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    float dx = b.x - a.x, dy = b.y - a.y;
    volatile float xx = dx * dx, yy = dy * dy;
    return yy + xx;
}
static const cr_stock_kdk_entry_t *entry(const cr_stock_kdk_t *doc, const char *name,
                                         cr_stock_kdk_type_t kind, size_t count) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    return e && e->type == kind && e->count == count ? e : NULL;
}
int cr_stock_kdk_width(const cr_stock_kdk_t *doc, unsigned road_class, unsigned lanes,
                       float *surface, float *with_border) {
    const cr_stock_kdk_entry_t *width =
        entry(doc, "LaneWidth", CR_STOCK_SIZE_ARRAY, CR_STOCK_KDK_ROAD_CLASSES);
    const cr_stock_kdk_entry_t *border =
        entry(doc, "BorderMarkingWidth", CR_STOCK_SIZE_ARRAY, CR_STOCK_KDK_ROAD_CLASSES);
    const cr_stock_kdk_entry_t *consider =
        entry(doc, "ConsiderLaneNumberForStreetWidth", CR_STOCK_BOOL, 1);
    float w, b;
    if (!surface || !with_border) {
        return 0;
    }
    *surface = *with_border = 0;
    if (!width || !border || !consider || road_class >= CR_STOCK_KDK_ROAD_CLASSES) {
        return 0;
    }
    if (!isfinite(width->numbers[road_class]) || width->numbers[road_class] <= 0 ||
        !isfinite(border->numbers[road_class]) || border->numbers[road_class] < 0) {
        return 0;
    }
    if (!consider->numbers[0] || !lanes) {
        lanes = 1;
    }
    w = width->numbers[road_class] * (float)lanes + (float)(lanes - 1) * stock_inter_lane_gap;
    b = w + 2 * border->numbers[road_class];
    if (!isfinite(w) || !isfinite(b) || w <= 0 || b < w) {
        return 0;
    }
    *surface = w;
    *with_border = b;
    return 1;
}
static cr_stock_kdk_point_t interpolate(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b,
                                        float amount, float length) {
    cr_stock_kdk_point_t p;
    p.x = a.x + (b.x - a.x) * amount / length;
    p.y = a.y + (b.y - a.y) * amount / length;
    p.z = a.z + (b.z - a.z) * amount / length;
    return p;
}
int cr_stock_kdk_trim(cr_stock_kdk_path_t *path, float start, float end) {
    cr_stock_kdk_path_t work;
    float total = 0, amount;
    size_t i;
    if (!path || path->count < 2 || path->count > CR_STOCK_KDK_MAX_POINTS || !isfinite(start) ||
        !isfinite(end) || start >= 1 || end >= 1 || start + end >= 1) {
        return 0;
    }
    for (i = 0; i < path->count; ++i) {
        if (!finite_point(path->points[i])) {
            return 0;
        }
    }
    /* Native cached planar length accumulates from the last segment backwards. */
    for (i = path->count - 1; i; --i) {
        float length = distance(path->points[i - 1], path->points[i]);
        if (!isfinite(length) || length <= 0) {
            return 0;
        }
        total += length;
    }
    if (!isfinite(total) || total <= 0) {
        return 0;
    }
    work.count = path->count;
    memcpy(work.points, path->points, path->count * sizeof(path->points[0]));
    amount = total * start;
    while (start != 0 && work.count > 1) {
        float length = distance(work.points[0], work.points[1]);
        if (amount <= length) {
            work.points[0] = interpolate(work.points[0], work.points[1], amount, length);
            break;
        }
        amount -= length;
        memmove(work.points, work.points + 1, --work.count * sizeof(work.points[0]));
    }
    amount = total * end;
    while (end != 0 && work.count > 1) {
        size_t last = work.count - 1;
        float length = distance(work.points[last], work.points[last - 1]);
        if (amount <= length) {
            work.points[last] =
                interpolate(work.points[last], work.points[last - 1], amount, length);
            break;
        }
        amount -= length;
        --work.count;
    }
    for (i = 0; i < work.count; ++i) {
        if (!finite_point(work.points[i])) {
            return 0;
        }
    }
    path->count = work.count;
    memcpy(path->points, work.points, work.count * sizeof(path->points[0]));
    return 1;
}
static int triangle(cr_stock_kdk_mesh_t *out, cr_stock_kdk_point_t a, cr_stock_kdk_point_t b,
                    cr_stock_kdk_point_t c, uint32_t color) {
    cr_stock_kdk_triangle_t *t;
    volatile float cross_a = (b.x - a.x) * (c.y - a.y);
    volatile float cross_b = (b.y - a.y) * (c.x - a.x);
    float area = cross_a - cross_b;
    if (!finite_point(a) || !finite_point(b) || !finite_point(c) || !isfinite(area) || area < 0) {
        return 0;
    }
    if (out->count == CR_STOCK_KDK_MAX_TRIANGLES) {
        return 0;
    }
    t = out->triangles + out->count++;
    t->p[0] = a;
    t->p[1] = b;
    t->p[2] = c;
    t->color = color;
    return 1;
}
static int strip(cr_stock_kdk_mesh_t *out, const cr_stock_kdk_path_t *a,
                 const cr_stock_kdk_path_t *b, uint32_t color) {
    size_t i = 0, j = 0;
    if (a->count < 2 || b->count < 2 || a->count > CR_STOCK_KDK_MAX_POINTS ||
        b->count > CR_STOCK_KDK_MAX_POINTS) {
        return 0;
    }
    for (i = 0; i < a->count; ++i) {
        if (!finite_point(a->points[i]) || a->points[i].z != 0) {
            return 0;
        }
    }
    for (j = 0; j < b->count; ++j) {
        if (!finite_point(b->points[j]) || b->points[j].z != 0) {
            return 0;
        }
    }
    i = j = 0;
    /* Native ea6c30 advances the boundary with the shorter cross-diagonal.
     * Ties advance the second side. This subset excludes foldbacks requiring
     * its nonlocal orientation/nearest-point recovery branches. */
    while (i + 1 < a->count || j + 1 < b->count) {
        if (j + 1 == b->count ||
            (i + 1 < a->count && squared_distance(a->points[i + 1], b->points[j]) <
                                     squared_distance(a->points[i], b->points[j + 1]))) {
            if (!triangle(out, a->points[i], b->points[j], a->points[i + 1], color)) {
                return 0;
            }
            ++i;
        } else {
            if (!triangle(out, a->points[i], b->points[j], b->points[j + 1], color)) {
                return 0;
            }
            ++j;
        }
    }
    return 1;
}
int cr_stock_kdk_strip(const cr_stock_kdk_path_t *left, const cr_stock_kdk_path_t *right,
                       uint32_t color, cr_stock_kdk_mesh_t *out) {
    if (!out) {
        return 0;
    }
    out->count = 0;
    if (!left || !right || !strip(out, left, right, color)) {
        out->count = 0;
        return 0;
    }
    return 1;
}
int cr_stock_kdk_road_mesh(const cr_stock_kdk_t *doc, const cr_stock_kdk_path_t *axis,
                           unsigned road_class, unsigned lanes, cr_stock_kdk_mesh_t *out) {
    cr_stock_kdk_path_t sides[CR_STOCK_KDK_SIDE_COUNT];
    const cr_stock_kdk_entry_t *road =
        entry(doc, "RoadColor", CR_STOCK_COLOR_ARRAY, CR_STOCK_KDK_ROAD_CLASSES);
    const cr_stock_kdk_entry_t *border =
        entry(doc, "BorderMarkingColor", CR_STOCK_COLOR_ARRAY, CR_STOCK_KDK_ROAD_CLASSES);
    float width, outer;
    size_t i;
    if (!out) {
        return 0;
    }
    out->count = 0;
    if (!road || !border || !cr_stock_kdk_width(doc, road_class, lanes, &width, &outer)) {
        return 0;
    }
    for (i = 0; i < CR_STOCK_KDK_SIDE_COUNT; ++i) {
        float offset = (i < 2 ? width : outer) * .5f * (i % 2 ? 1 : -1);
        if (!cr_stock_kdk_offset(axis, offset, sides + i)) {
            return 0;
        }
    }
    if (!strip(out, sides, sides + 1, road->colors[road_class]) ||
        !strip(out, sides + 2, sides, border->colors[road_class]) ||
        !strip(out, sides + 1, sides + 3, border->colors[road_class])) {
        out->count = 0;
        return 0;
    }
    return 1;
}
static int build(const cr_stock_kdk_t *doc, const cr_stock_kdk_prepared_t *input,
                 cr_stock_kdk_mesh_t *out) {
    const cr_stock_kdk_entry_t *road =
        entry(doc, "RoadColor", CR_STOCK_COLOR_ARRAY, CR_STOCK_KDK_ROAD_CLASSES);
    const cr_stock_kdk_entry_t *border =
        entry(doc, "BorderMarkingColor", CR_STOCK_COLOR_ARRAY, CR_STOCK_KDK_ROAD_CLASSES);
    size_t i, j;
    if (!input || !road || !border || input->central_class >= CR_STOCK_KDK_ROAD_CLASSES ||
        input->road_count < 2 || input->road_count > CR_STOCK_KDK_MAX_ROADS ||
        input->central_contour.count < (input->road_count == 2 ? 2 : 3) ||
        input->central_contour.count > CR_STOCK_KDK_MAX_POINTS) {
        return 0;
    }
    for (i = 0; i < input->central_contour.count; ++i) {
        if (!finite_point(input->central_contour.points[i]) ||
            input->central_contour.points[i].z != 0) {
            return 0;
        }
    }
    /* Retain the native fan's zero-index prefix, including degenerate faces. */
    for (i = 0; i < input->central_contour.count - 2; ++i) {
        cr_stock_kdk_point_t p = input->central_contour.points[0];
        if (!triangle(out, p, p, p, road->colors[input->central_class])) {
            return 0;
        }
    }
    for (i = 1; i + 1 < input->central_contour.count; ++i) {
        if (!triangle(out, input->central_contour.points[0], input->central_contour.points[i],
                      input->central_contour.points[i + 1], road->colors[input->central_class])) {
            return 0;
        }
    }
    for (i = 0; i < input->road_count; ++i) {
        const cr_stock_kdk_approach_t *r = input->roads + i;
        cr_stock_kdk_path_t sides[CR_STOCK_KDK_SIDE_COUNT];
        float width, outer;
        if (!cr_stock_kdk_width(doc, r->road_class, r->lane_count, &width, &outer)) {
            return 0;
        }
        for (j = 0; j < CR_STOCK_KDK_SIDE_COUNT; ++j) {
            float offset = (j < 2 ? width : outer) * 0.5f * (j % 2 ? 1 : -1);
            if (!cr_stock_kdk_offset(&r->axis, offset, sides + j) ||
                !cr_stock_kdk_trim(sides + j, r->cut_start[j], r->cut_end[j])) {
                return 0;
            }
        }
        if (!strip(out, sides, sides + 1, road->colors[r->road_class]) ||
            !strip(out, sides + 2, sides, border->colors[r->road_class]) ||
            !strip(out, sides + 1, sides + 3, border->colors[r->road_class])) {
            return 0;
        }
    }
    return 1;
}
int cr_stock_kdk_build(const cr_stock_kdk_t *doc, const cr_stock_kdk_prepared_t *input,
                       cr_stock_kdk_mesh_t *out) {
    if (!out) {
        return 0;
    }
    out->count = 0;
    if (!build(doc, input, out)) {
        out->count = 0;
        return 0;
    }
    return 1;
}
