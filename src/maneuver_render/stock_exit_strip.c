#include "stock_exit_strip.h"
#include <math.h>
#include <string.h>
static int finite_point(cr_stock_kdk_point_t p) {
    return isfinite(p.x) && isfinite(p.y) && p.z == 0;
}
static int offset_polygon(const cr_stock_exit_curve_t *c, float offset,
                          cr_stock_exit_curve_t *out) {
    float nx[3], ny[3];
    for (unsigned i = 0; i < 3; ++i) {
        float dx = c->p[i + 1].x - c->p[i].x, dy = c->p[i + 1].y - c->p[i].y;
        float n = sqrtf(dx * dx + dy * dy);
        if (!isfinite(n) || n <= 0) {
            return 0;
        }
        nx[i] = dy * (1 / n);
        ny[i] = -dx * (1 / n);
    }
    *out = *c;
    for (unsigned i = 0; i < 4; ++i) {
        float x, y;
        if (i == 0 || i == 3) {
            unsigned j = i ? 2 : 0;
            x = nx[j] * offset;
            y = ny[j] * offset;
        } else {
            float dot = nx[i - 1] * nx[i] + ny[i - 1] * ny[i];
            /* Bounded forward-facing local control-polygon corners. */
            if (!isfinite(dot) || dot <= 0) {
                return 0;
            }
            float scale = offset / (1 + dot);
            x = (nx[i - 1] + nx[i]) * scale;
            y = (ny[i - 1] + ny[i]) * scale;
        }
        out->p[i].x += x;
        out->p[i].y += y;
        if (!finite_point(out->p[i])) {
            return 0;
        }
    }
    /* The native polyline offset removes a reversed middle edge. EAF8C4
     * then uses the remaining interior corner for both cubic controls. The
     * retained corner follows the signed offset, not the turn-angle enum. */
    float middle_x = out->p[2].x - out->p[1].x;
    float middle_y = out->p[2].y - out->p[1].y;
    if (middle_x * (c->p[2].x - c->p[1].x) + middle_y * (c->p[2].y - c->p[1].y) < 0) {
        if (offset > 0) {
            out->p[2] = out->p[1];
        } else {
            out->p[1] = out->p[2];
        }
    }
    return 1;
}
int cr_stock_exit_curve_offset(const cr_stock_exit_curve_t *c, float start, float end,
                               cr_stock_exit_curve_t *out) {
    cr_stock_exit_curve_t first, last;
    if (!c || !out || !isfinite(start) || !isfinite(end)) {
        return 0;
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (!finite_point(c->p[i])) {
            return 0;
        }
    }
    if (!offset_polygon(c, start, &first) || !offset_polygon(c, end, &last)) {
        return 0;
    }
    first.p[2] = last.p[2];
    first.p[3] = last.p[3];
    *out = first;
    return 1;
}
static float length(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    float x = b.x - a.x, y = b.y - a.y;
    return sqrtf(x * x + y * y);
}
static float area(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b, cr_stock_kdk_point_t c) {
    volatile float first = (b.x - a.x) * (c.y - a.y);
    volatile float second = (b.y - a.y) * (c.x - a.x);
    return first - second;
}
static int compile(const cr_stock_exit_curve_t *c, unsigned depth, float lower_start,
                   float lower_end, float upper_start, float upper_end, float pattern, float offset,
                   int reject_folds, cr_stock_exit_strip_t *out) {
    cr_stock_exit_strip_t result = {0};
    cr_stock_exit_curve_t lower, upper;
    cr_stock_kdk_path_t l, u;
    if (!out || !isfinite(pattern) || pattern <= 0 || !isfinite(offset) ||
        lower_start > upper_start || lower_end > upper_end ||
        (lower_start == upper_start && lower_end == upper_end) ||
        !cr_stock_exit_curve_offset(c, lower_start, lower_end, &lower) ||
        !cr_stock_exit_curve_offset(c, upper_start, upper_end, &upper) ||
        !cr_stock_exit_curve_native_sample(&lower, depth, &l) ||
        !cr_stock_exit_curve_native_sample(&upper, depth, &u) || l.count != u.count ||
        l.count > CR_EXIT_CURVE_STRIP_POINTS) {
        return 0;
    }
    result.count = (unsigned)l.count;
    memcpy(result.positions, l.points, l.count * sizeof(l.points[0]));
    memcpy(result.positions + l.count, u.points, u.count * sizeof(u.points[0]));
    float along = 0;
    for (unsigned i = 0; i < result.count; ++i) {
        if (i) {
            float a = length(l.points[i - 1], l.points[i]);
            float b = length(u.points[i - 1], u.points[i]);
            along += (a + b) * .5f;
            if (!isfinite(along) ||
                (reject_folds &&
                 (a <= 0 || b <= 0 || area(l.points[i - 1], u.points[i - 1], l.points[i]) < 0 ||
                  area(u.points[i - 1], u.points[i], l.points[i]) < 0))) {
                return 0;
            }
            unsigned n = result.count;
            unsigned short indices[6] = {(unsigned short)(i - 1), (unsigned short)(n + i - 1),
                                         (unsigned short)i,       (unsigned short)(n + i - 1),
                                         (unsigned short)(n + i), (unsigned short)i};
            memcpy(result.indices + result.index_count, indices, sizeof(indices));
            result.index_count += 6;
        }
        result.uv[i][0] = 0;
        result.uv[i + result.count][0] = 1;
        result.uv[i][1] = result.uv[i + result.count][1] = (along + offset) / pattern;
        if (!isfinite(result.uv[i][1])) {
            return 0;
        }
    }
    *out = result;
    return 1;
}
int cr_stock_exit_strip_compile(const cr_stock_exit_curve_t *c, unsigned depth, float lower_start,
                                float lower_end, float upper_start, float upper_end, float pattern,
                                cr_stock_exit_strip_t *out) {
    return compile(c, depth, lower_start, lower_end, upper_start, upper_end, pattern, 0, 1, out);
}
int cr_stock_exit_strip_offset_compile(const cr_stock_exit_curve_t *c, unsigned depth,
                                       float lower_start, float lower_end, float upper_start,
                                       float upper_end, float pattern, float offset,
                                       cr_stock_exit_strip_t *out) {
    return compile(c, depth, lower_start, lower_end, upper_start, upper_end, pattern, offset, 0,
                   out);
}
int cr_stock_exit_strip_range_compile(const cr_stock_exit_curve_t *c, unsigned depth,
                                      float lower_start, float lower_end, float upper_start,
                                      float upper_end, float v_start, float v_end,
                                      cr_stock_exit_strip_t *out) {
    cr_stock_exit_strip_t result;
    if (!out || !isfinite(v_start) || !isfinite(v_end) || v_start == v_end ||
        !cr_stock_exit_strip_offset_compile(c, depth, lower_start, lower_end, upper_start,
                                            upper_end, 1, 0, &result)) {
        return 0;
    }
    /* Unit pattern: V holds the distance along the strip. */
    float period = result.uv[result.count - 1][1] / (v_end - v_start);
    float offset = v_start * period;
    for (unsigned i = 0; i < result.count; ++i) {
        float v = (offset + result.uv[i][1]) / period;
        if (!isfinite(v)) {
            return 0;
        }
        result.uv[i][1] = result.uv[i + result.count][1] = v;
    }
    *out = result;
    return 1;
}

int cr_stock_exit_strip_band(const cr_stock_exit_curve_t *c, unsigned depth, float lower_start,
                             float lower_end, float upper_start, float upper_end, float pattern,
                             unsigned band, float lane_width, cr_stock_exit_strip_t *out) {
    cr_stock_exit_strip_t result;
    if (!out || !isfinite(lane_width) || lane_width <= 0 ||
        (band != CR_EXIT_BAND_LANE && band != CR_EXIT_BAND_DASH && band != CR_EXIT_BAND_TAPER_GAP &&
         (band < CR_EXIT_BAND_GROW_LANE_FIRST || band > CR_EXIT_BAND_SHRINK_GAP_FIRST)) ||
        !compile(c, depth, lower_start, lower_end, upper_start, upper_end, pattern, 0, 0,
                 &result)) {
        return 0;
    }
    if (band != CR_EXIT_BAND_LANE && band != CR_EXIT_BAND_DASH) {
        float total = result.uv[result.count - 1][1];
        if (total <= 0) {
            return 0;
        }
        int grow = band == CR_EXIT_BAND_GROW_LANE_FIRST || band == CR_EXIT_BAND_GROW_GAP_FIRST;
        for (unsigned i = 0; i < result.count; ++i) {
            float v = result.uv[i][1] / total;
            result.uv[i][1] = result.uv[i + result.count][1] = grow ? -v : v;
            if (band == CR_EXIT_BAND_TAPER_GAP) {
                result.uv[i][0] = result.uv[i + result.count][0] = 0;
            } else {
                float u = 1 - length(result.positions[i], result.positions[i + result.count]) /
                                  lane_width;
                result.uv[i][0] = band <= CR_EXIT_BAND_SHRINK_LANE_FIRST ? u : 1;
                result.uv[i + result.count][0] = band <= CR_EXIT_BAND_SHRINK_LANE_FIRST ? 1 : u;
            }
        }
    }
    *out = result;
    return 1;
}
