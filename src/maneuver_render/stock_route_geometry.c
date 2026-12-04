#include "stock_route_geometry.h"
#include "stock_original.h"
#include "visual_style.h"
#include "stock_kdk_arrow.h"
#include "stock_path_trim.h"
#include <math.h>
#include <string.h>
static cr_stock_kdk_arrow_t arrow;
static cr_stock_kdk_path_t axis;
static cr_stock_kdk_point_t window[RPATH_MAX_PTS];
static const route_path_t *source_route;
static float sampled_distance[CR_STOCK_KDK_MAX_POINTS],
    body_source_distance[CR_STOCK_KDK_MAX_POINTS];
static float setting(const char *name) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(cr_stock_original_kdk(), name);
    return e && e->count == 1 && (e->type == CR_STOCK_SIZE || e->type == CR_STOCK_FLOAT)
               ? e->numbers[0]
               : 0;
}
float cr_stock_route_head_length(float width) {
    float w = setting("ArrowLineWidth");
    return w > 0 ? setting("ArrowHeadLength") / cr_stock_original_units() *
                       (width / CR_STYLE_ARROW_WIDTH)
                 : 0;
}
float cr_stock_route_base_y(void) {
    float units = cr_stock_original_units();
    return units > 0 ? setting("ArrowZOffset") / units : 0;
}
float cr_stock_route_top_y(void) {
    float units = cr_stock_original_units();
    return units > 0 ? cr_stock_route_base_y() +
                           (setting("ArrowHeight") + setting("ArrowBevelRadius")) / units
                     : 0;
}
float cr_stock_route_min_radius(void) {
    float surface, outer, units = cr_stock_original_units();
    if (units <= 0 || !cr_stock_kdk_width(cr_stock_original_kdk(), 4, 1, &surface, &outer)) {
        return 0;
    }
    return (fmaxf(outer * .5f, setting("ArrowLineWidth") * .5f) + setting("ArrowBevelRadius")) /
           units;
}
static float clamp01(float x) {
    return x < 0 ? 0 : x > 1 ? 1 : x;
}
static float lift_at(float d, float first, float second, float restart) {
    const float entry = RPATH_ANIMATION_EXTENSION, ramp = .25f;
    if (restart > 0 && d >= restart) {
        return clamp01((d - restart - entry) / ramp) * second;
    }
    if (restart > 0 && d > restart - entry) {
        float t = clamp01((d - (restart - entry)) / entry);
        return clamp01((d - entry) / ramp) * first * (1 - t * t * (3 - 2 * t));
    }
    return clamp01((d - entry) / ramp) * first;
}
static cr_stock_kdk_point_t source_point(const route_path_t *p, float d) {
    int lo = 0, hi = p->pt_count - 1;
    float f;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (p->dist[mid] < d) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    f = (d - p->dist[lo]) / (p->dist[hi] - p->dist[lo]);
    return (cr_stock_kdk_point_t){p->px[lo] + f * (p->px[hi] - p->px[lo]),
                                  p->py[lo] + f * (p->py[hi] - p->py[lo]), 0};
}
static float source_distance(float d, float units) {
    size_t lo = 0, hi = arrow.body.count - 1;
    if (d <= 0) {
        return body_source_distance[0] + d / units;
    }
    if (d >= arrow.body_distances[hi]) {
        return body_source_distance[hi] + (d - arrow.body_distances[hi]) / units;
    }
    while (hi - lo > 1) {
        size_t mid = (lo + hi) / 2;
        if (arrow.body_distances[mid] < d) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return body_source_distance[lo] + (d - arrow.body_distances[lo]) *
                                          (body_source_distance[hi] - body_source_distance[lo]) /
                                          (arrow.body_distances[hi] - arrow.body_distances[lo]);
}
static int vertex(route_mesh_t *out, cr_stock_kdk_point_t p, cr_stock_kdk_point_t n, float d,
                  float coverage, float units, float base, int raised, float first, float second,
                  float restart) {
    float *v;
    if (out->vert_count >= RMESH_MAX_VERTS || !isfinite(d)) {
        return 0;
    }
    v = out->verts + out->vert_count * 6;
    v[0] = p.x / units;
    v[2] = p.y / units;
    v[1] = base + (raised ? p.z / units : 0) + lift_at(d, first, second, restart);
    if (first != 0 || second != 0) {
        const float delta = .0001f;
        cr_stock_kdk_point_t a = source_point(source_route, d - delta),
                             b = source_point(source_route, d + delta);
        float dx = b.x - a.x, dy = b.y - a.y, length = sqrtf(dx * dx + dy * dy);
        float slope = (lift_at(d + delta, first, second, restart) -
                       lift_at(d - delta, first, second, restart)) /
                      (2 * delta);
        if (length > 0) {
            n.x -= n.z * slope * dx / length;
            n.y -= n.z * slope * dy / length;
        }
        length = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
        if (!isfinite(length) || length <= 0) {
            return 0;
        }
        n.x /= length;
        n.y /= length;
        n.z /= length;
    }
    v[3] = n.x;
    v[4] = n.z;
    v[5] = n.y;
    out->path_dist[out->vert_count] = d;
    out->coverage[out->vert_count++] = coverage;
    return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}
int cr_stock_route_mesh(const route_path_t *p, route_mesh_t *out, float base, float top, float t0,
                        float t1, int cap_start, int cap_end, int tip, float first, float second,
                        float restart) {
    const cr_stock_kdk_t *doc = cr_stock_original_kdk();
    float units = cr_stock_original_units(), start, end, scale;
    size_t i, j, k, cursor = 0, window_points, stride, ordinal = 0;
    int raised = top > base;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!doc || units <= 0 || !p || p->pt_count < 2 || p->pt_count > RPATH_MAX_PTS ||
        !isfinite(p->total_length) || p->total_length <= 0 || !isfinite(t0) || !isfinite(t1) ||
        !isfinite(base) || !isfinite(top) || !isfinite(first) || !isfinite(second) ||
        !isfinite(restart)) {
        return 0;
    }
    t0 = clamp01(t0);
    t1 = clamp01(t1);
    if (t0 >= t1) {
        return 0;
    }
    for (i = 0; i < (size_t)p->pt_count; ++i) {
        if (!isfinite(p->px[i]) || !isfinite(p->py[i]) || !isfinite(p->dist[i]) ||
            (i && p->dist[i] <= p->dist[i - 1])) {
            return 0;
        }
    }
    source_route = p;
    start = t0 * p->total_length;
    end = t1 * p->total_length;
    scale = rpath_arrow_scale_at(p, end);
    if (!isfinite(scale) || scale <= 0) {
        return 0;
    }
    /* Recover the visible axis with the stock prefix/suffix removal kernel.
     * Z carries source distance through clipping; native distance uses XY only.
     * It is reset before the geometric sweep supplies the original profile Z. */
    window_points = (size_t)p->pt_count;
    for (i = 0; i < window_points; ++i) {
        window[i] = (cr_stock_kdk_point_t){p->px[i] * units, p->py[i] * units, p->dist[i]};
    }
    if (!cr_stock_path_trim_back(window, &window_points, (p->total_length - end) * units) ||
        !cr_stock_path_trim_front(window, &window_points, start * units) || window_points < 2) {
        return 0;
    }
    axis.count = 0;
    /* Long combined windows retain bounded sampling by source index. */
    stride = (window_points - 2 + CR_STOCK_KDK_MAX_POINTS - 3) / (CR_STOCK_KDK_MAX_POINTS - 2);
    if (stride < 1) {
        stride = 1;
    }
    for (i = 0; i < window_points; ++i) {
        if (i == 0 || i + 1 == window_points || ordinal++ % stride == 0) {
            if (axis.count >= CR_STOCK_KDK_MAX_POINTS) {
                return 0;
            }
            sampled_distance[axis.count] = window[i].z;
            axis.points[axis.count++] = (cr_stock_kdk_point_t){window[i].x, window[i].y, 0};
        }
    }
    if (tip) {
        if (!cr_stock_kdk_arrow_from_body(doc, scale, &axis, &arrow)) {
            return 0;
        }
    } else if (!cr_stock_kdk_shaft_from_body(doc, scale, &axis, &arrow)) {
        return 0;
    }
    for (i = 0; i < arrow.body.count; ++i) {
        while (cursor < axis.count && (arrow.body.points[i].x != axis.points[cursor].x ||
                                       arrow.body.points[i].y != axis.points[cursor].y)) {
            ++cursor;
        }
        if (cursor == axis.count) {
            return 0;
        }
        body_source_distance[i] = sampled_distance[cursor++];
    }
    for (i = 0; i < arrow.index_count; i += 3) {
        int skip = 0;
        for (j = 0; j < 3; ++j) {
            k = arrow.indices[i + j];
            if (tip) {
                if (!cap_start && k >= arrow.vertex_count - 10) {
                    skip = 1;
                }
            } else {
                if (!cap_start && k >= 6 * arrow.body.count && k < 6 * arrow.body.count + 6) {
                    skip = 1;
                }
                if (!cap_end && k >= 6 * arrow.body.count + 6) {
                    skip = 1;
                }
            }
        }
        if (skip) {
            continue;
        }
        for (j = 0; j < 3; ++j) {
            k = arrow.indices[i + j];
            if (!vertex(out, arrow.vertices[k], arrow.normals[k],
                        source_distance(arrow.distances[k], units), 1, units, base, raised, first,
                        second, restart)) {
                goto fail;
            }
        }
    }
    out->valid = out->vert_count > 0;
    return out->valid;
fail:
    memset(out, 0, sizeof(*out));
    return 0;
}
