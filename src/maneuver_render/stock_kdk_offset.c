#include "stock_kdk_geometry.h"
#include <math.h>
#include <string.h>

/* Limits of the recovered local-miter subset, not native style settings. */
static const float min_turn_cosine = 0.7071067811865475f;
static const float parallel_epsilon = 1e-6f;
static int offset_path(const cr_stock_kdk_path_t *axis, float offset, cr_stock_kdk_path_t *out) {
    size_t i;
    float previous_dx = 0, previous_dy = 0, previous_length = 0;
    if (!axis || axis->count < 2 || axis->count > CR_STOCK_KDK_MAX_POINTS || !isfinite(offset)) {
        return 0;
    }
    for (i = 0; i < axis->count; ++i) {
        cr_stock_kdk_point_t p = axis->points[i];
        if (!isfinite(p.x) || !isfinite(p.y) || p.z != 0) {
            return 0;
        }
    }
    for (i = 1; i < axis->count; ++i) {
        cr_stock_kdk_point_t a = axis->points[i - 1], b = axis->points[i];
        float dx = b.x - a.x, dy = b.y - a.y;
        volatile float xx = dx * dx, yy = dy * dy;
        float length = sqrtf(xx + yy);
        float nx, ny;
        if (!isfinite(length) || length <= 0) {
            return 0;
        }
        /* Native normalizes the perpendicular with a float reciprocal. */
        nx = dy * (1.0f / length);
        ny = -dx * (1.0f / length);
        {
            volatile float shift_x = nx * offset, shift_y = ny * offset;
            a.x += shift_x;
            a.y += shift_y;
            b.x += shift_x;
            b.y += shift_y;
        }
        if (i == 1) {
            out->points[out->count++] = a;
        } else {
            cr_stock_kdk_point_t old_start = out->points[out->count - 2];
            cr_stock_kdk_point_t old_end = out->points[out->count - 1];
            float ox = old_end.x - old_start.x, oy = old_end.y - old_start.y;
            float bx = b.x - a.x, by = b.y - a.y;
            /* ea4aa0 rounds products/subtractions to float, divides in double,
             * then evaluates the intersection on the NEW segment in double.
             * Explicit product stores prevent host FMA from changing ties. */
            volatile float cross_a = bx * oy, cross_b = by * ox;
            float determinant = cross_a - cross_b;
            float scale = previous_length * length;
            float dot = previous_dx * dx + previous_dy * dy;
            cr_stock_kdk_point_t corner;
            if (!isfinite(scale) || !isfinite(determinant) || !isfinite(dot) ||
                dot < min_turn_cosine * scale) {
                return 0;
            }
            if (fabsf(determinant) <= parallel_epsilon * scale) {
                corner = a;
            } else {
                float vx = a.x - old_start.x, vy = a.y - old_start.y;
                volatile float n1 = vy * ox, n2 = vx * oy;
                volatile float m1 = vy * bx, m2 = vx * by;
                float numerator = n1 - n2, old_numerator = m1 - m2;
                double u = (double)numerator / (double)determinant;
                double t = (double)old_numerator / (double)determinant;
                volatile double step_x = (double)bx * u, step_y = (double)by * u;
                /* Nonlocal trimming / extension recovery is not ported. */
                if (!isfinite(t) || !isfinite(u) || t <= 0 || t >= 2 || u <= -1 || u >= 1) {
                    return 0;
                }
                corner = (cr_stock_kdk_point_t){(float)((double)a.x + step_x),
                                                (float)((double)a.y + step_y), 0};
            }
            out->points[out->count - 1] = corner;
        }
        out->points[out->count++] = b;
        previous_dx = dx;
        previous_dy = dy;
        previous_length = length;
    }
    for (i = 0; i < out->count; ++i) {
        if (!isfinite(out->points[i].x) || !isfinite(out->points[i].y)) {
            return 0;
        }
    }
    return 1;
}
int cr_stock_kdk_offset(const cr_stock_kdk_path_t *axis, float offset, cr_stock_kdk_path_t *out) {
    if (!out || out == axis) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!offset_path(axis, offset, out)) {
        out->count = 0;
        return 0;
    }
    return 1;
}
