#include "stock_kdk_geometry.h"
#include <float.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

static const float stock_pi = 3.14159265358979323846f;
/* Numeric tolerance for recognizing opposite float directions, not a recovered
 * native fallback-angle threshold or a selectable style setting. */
static const float direction_epsilon = 1e-6f;
static const float coincident_point_epsilon = 1e-5f;
typedef struct {
    float dx, dy, length, angle;
    float widths[2];
    cr_stock_kdk_path_t sides[CR_STOCK_KDK_SIDE_COUNT];
    float lengths[CR_STOCK_KDK_SIDE_COUNT];
    cr_stock_kdk_point_t corner[2];
    size_t corner_count;
} road_work_t;

static unsigned central_class(const cr_stock_kdk_road_t *roads, const road_work_t *work,
                              const size_t *order, size_t count) {
    size_t eligible[CR_STOCK_KDK_MAX_ROADS], n = 0, i, j;
    unsigned road_class;
    /* Native ae4814 groups by class and metadata-list length. This input model
     * has no lane-direction lists: all lengths are zero. Include whole groups
     * in ascending class order until at least two records are available. */
    for (road_class = 0; road_class < CR_STOCK_KDK_ROAD_CLASSES && n < 2; ++road_class) {
        for (i = count; i; --i) {
            size_t index = order[i - 1];
            if (roads[index].road_class == road_class) {
                eligible[n++] = index;
            }
        }
    }
    if (n == 2) {
        return roads[eligible[0]].road_class;
    }
    {
        float best = FLT_MAX;
        size_t selected = eligible[0];
        for (i = n - 1; i; --i) {
            for (j = i; j; --j) {
                float difference = fabsf(work[eligible[i]].angle - work[eligible[j - 1]].angle);
                float error;
                if (difference > stock_pi) {
                    difference = 2 * stock_pi - difference;
                }
                error = stock_pi - difference;
                if (error < best) {
                    best = error;
                    selected = eligible[i];
                }
            }
        }
        return roads[selected].road_class;
    }
}
static float segment_length(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    float dx = b.x - a.x, dy = b.y - a.y;
    volatile float xx = dx * dx, yy = dy * dy;
    return sqrtf(yy + xx);
}
static float path_length(const cr_stock_kdk_path_t *path) {
    size_t i;
    float total = 0;
    for (i = path->count - 1; i; --i) {
        float length = segment_length(path->points[i - 1], path->points[i]);
        if (!isfinite(length) || length <= 0) {
            return 0;
        }
        total += length;
    }
    return isfinite(total) ? total : 0;
}
static float cross(float ax, float ay, float bx, float by) {
    volatile float a = ax * by, b = ay * bx;
    return a - b;
}
/* Local unambiguous subset of native e9fce0/e9f38c: segment pairs, first-end
 * backward extension and normalized distance along EACH complete side. */
static int side_intersection(const cr_stock_kdk_path_t *a, const cr_stock_kdk_path_t *b,
                             float length_a, float length_b, float *cut_a, float *cut_b,
                             cr_stock_kdk_point_t *point) {
    size_t i, j;
    float before_a = 0;
    int found = 0;
    for (i = 0; i + 1 < a->count; ++i) {
        cr_stock_kdk_point_t p = a->points[i], next_a = a->points[i + 1];
        float ax = next_a.x - p.x, ay = next_a.y - p.y;
        float segment_a = segment_length(p, next_a);
        float before_b = length_b;
        for (j = b->count - 1; j; --j) {
            cr_stock_kdk_point_t q = b->points[j - 1], next_b = b->points[j];
            float bx = next_b.x - q.x, by = next_b.y - q.y;
            float segment_b = segment_length(q, next_b);
            float determinant = cross(ax, ay, bx, by);
            double t, u;
            cr_stock_kdk_point_t candidate;
            before_b -= segment_b;
            /* Subtraction from the reverse-summed length can leave a
             * spurious nonzero prefix at the first point. Reset it exactly. */
            if (j == 1) {
                before_b = 0;
            }
            if (fabsf(determinant) <= direction_epsilon * segment_a * segment_b) {
                continue;
            }
            t = (double)cross(q.x - p.x, q.y - p.y, bx, by) / determinant;
            u = (double)cross(q.x - p.x, q.y - p.y, ax, ay) / determinant;
            if (!isfinite(t) || !isfinite(u) || t > 1 || u > 1 || (t < 0 && i != 0) ||
                (u < 0 && j != 1)) {
                continue;
            }
            {
                volatile double x = (double)bx * u, y = (double)by * u;
                candidate =
                    (cr_stock_kdk_point_t){(float)((double)q.x + x), (float)((double)q.y + y), 0};
            }
            if (!isfinite(candidate.x) || !isfinite(candidate.y)) {
                return -1;
            }
            if (found) {
                /* Repeated segment endpoints are one intersection. Multiple
                 * distinct crossings need native continuation/recovery. */
                if (fabsf(candidate.x - point->x) > coincident_point_epsilon ||
                    fabsf(candidate.y - point->y) > coincident_point_epsilon) {
                    return -1;
                }
                continue;
            }
            {
                volatile float along_a = (float)t * segment_a;
                volatile float along_b = (float)u * segment_b;
                *cut_a = (before_a + along_a) / length_a;
                *cut_b = (before_b + along_b) / length_b;
            }
            *point = candidate;
            found = 1;
        }
        before_a += segment_a;
    }
    if (!found) {
        return 0;
    }
    return isfinite(*cut_a) && isfinite(*cut_b) && *cut_a < 1 && *cut_b < 1 ? 1 : -1;
}
static int pair(cr_stock_kdk_prepared_t *out, road_work_t *work, size_t a, size_t b) {
    road_work_t *p = work + a, *q = work + b;
    float determinant = cross(p->dx, p->dy, q->dx, q->dy);
    float dot = p->dx * q->dx + p->dy * q->dy;
    float scale = p->length * q->length;
    size_t border;
    if (!isfinite(determinant) || !isfinite(dot) || !isfinite(scale)) {
        return 0;
    }
    if (fabsf(determinant) <= direction_epsilon * scale) {
        if (dot >= 0) {
            return 0;
        }
    }
    /* Native Crossing also joins reflex angular gaps. Its negative first-end
     * cuts are already handled by side_intersection and the trim kernel. */
    for (border = 0; border < 2; ++border) {
        size_t left = border ? CR_STOCK_KDK_OUTER_LEFT : CR_STOCK_KDK_INNER_LEFT;
        size_t right = border ? CR_STOCK_KDK_OUTER_RIGHT : CR_STOCK_KDK_INNER_RIGHT;
        cr_stock_kdk_point_t corner;
        int result;
        int opposite = fabsf(determinant) <= direction_epsilon * scale;
        cr_stock_kdk_point_t origin_a = p->sides[left].points[0];
        cr_stock_kdk_point_t origin_b = q->sides[right].points[0];
        if (opposite && fabsf(origin_a.x - origin_b.x) <= coincident_point_epsilon &&
            fabsf(origin_a.y - origin_b.y) <= coincident_point_epsilon) {
            /* Shared collinear origins win over a later segment touching the
             * extension of the other approach. Retain the native duplicate. */
            result = 0;
        } else {
            result = side_intersection(p->sides + left, q->sides + right, p->lengths[left],
                                       q->lengths[right], out->roads[a].cut_start + left,
                                       out->roads[b].cut_start + right, &corner);
        }
        if (result < 0 || (!result && !opposite)) {
            return 0;
        }
        if (!border) {
            q->corner_count = result ? 1 : 2;
            if (result) {
                q->corner[0] = corner;
            } else {
                q->corner[0] = origin_a;
                q->corner[1] = origin_b;
            }
        }
    }
    return 1;
}
static int prepare_work(const cr_stock_kdk_t *doc, const cr_stock_kdk_road_t *roads, size_t count,
                        cr_stock_kdk_prepared_t *out, road_work_t *work) {
    size_t order[CR_STOCK_KDK_MAX_ROADS], i, j, descents = 0;
    const cr_stock_kdk_entry_t *consider =
        cr_stock_kdk_find(doc, "ConsiderLaneNumberForStreetWidth");
    if (!consider || consider->type != CR_STOCK_BOOL || consider->count != 1 ||
        consider->numbers[0] != 0) {
        return 0;
    }
    if (!roads || count < 2 || count > CR_STOCK_KDK_MAX_ROADS) {
        return 0;
    }
    memset(work, 0, count * sizeof(*work));
    for (i = 0; i < count; ++i) {
        const cr_stock_kdk_road_t *r = roads + i;
        road_work_t *w = work + i;
        size_t side;
        if (r->axis.count < 2 || r->axis.count > CR_STOCK_KDK_MAX_POINTS ||
            r->axis.points[0].x != 0 || r->axis.points[0].y != 0 || r->axis.points[0].z != 0 ||
            !cr_stock_kdk_width(doc, r->road_class, r->lane_count, w->widths, w->widths + 1)) {
            return 0;
        }
        w->dx = r->axis.points[1].x;
        w->dy = r->axis.points[1].y;
        for (side = 0; side < CR_STOCK_KDK_SIDE_COUNT; ++side) {
            float offset = w->widths[side < 2 ? 0 : 1] * .5f * (side % 2 ? 1 : -1);
            if (!cr_stock_kdk_offset(&r->axis, offset, w->sides + side)) {
                return 0;
            }
            w->lengths[side] = path_length(w->sides + side);
            if (w->lengths[side] <= 0) {
                return 0;
            }
        }
        w->length = sqrtf(w->dy * w->dy + w->dx * w->dx);
        if (!isfinite(w->length) || w->length <= 0) {
            return 0;
        }
        w->angle = (float)atan2((double)w->dy, (double)w->dx);
        if (w->angle < 0) {
            w->angle += 2 * stock_pi;
        }
        out->roads[i].axis = r->axis;
        out->roads[i].road_class = r->road_class;
        out->roads[i].lane_count = r->lane_count;
        order[i] = i;
    }
    /* Preserve an already counterclockwise circular order, including its
     * rotation. Native ae20e4 only sorts the records when that order is broken. */
    for (i = 0; i < count; ++i) {
        float a = work[i].angle, b = work[(i + 1) % count].angle;
        if (a == b) {
            return 0;
        }
        if (a > b) {
            ++descents;
        }
    }
    if (descents != 1) {
        for (i = 1; i < count; ++i) {
            size_t value = order[i];
            j = i;
            while (j && work[order[j - 1]].angle > work[value].angle) {
                order[j] = order[j - 1];
                --j;
            }
            order[j] = value;
        }
    }
    for (i = 0; i < count; ++i) {
        if (!pair(out, work, order[i], order[(i + 1) % count])) {
            return 0;
        }
    }
    out->central_class = central_class(roads, work, order, count);
    for (i = 0; i < count; ++i) {
        road_work_t *w = work + order[(i + 1) % count];
        for (j = 0; j < w->corner_count; ++j) {
            if (out->central_contour.count == CR_STOCK_KDK_MAX_POINTS) {
                return 0;
            }
            out->central_contour.points[out->central_contour.count++] = w->corner[j];
        }
    }
    out->road_count = count;
    return 1;
}
static int prepare(const cr_stock_kdk_t *doc, const cr_stock_kdk_road_t *roads, size_t count,
                   cr_stock_kdk_prepared_t *out) {
    road_work_t *work;
    int ok;
    if (count < 2 || count > CR_STOCK_KDK_MAX_ROADS) {
        return 0;
    }
    work = malloc(count * sizeof(*work));
    if (!work) {
        return 0;
    }
    ok = prepare_work(doc, roads, count, out, work);
    free(work);
    return ok;
}
int cr_stock_kdk_prepare(const cr_stock_kdk_t *doc, const cr_stock_kdk_road_t *roads, size_t count,
                         cr_stock_kdk_prepared_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!prepare(doc, roads, count, out)) {
        memset(out, 0, sizeof(*out));
        return 0;
    }
    return 1;
}
