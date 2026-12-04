#include "stock_path_trim.h"
#include <math.h>
#include <string.h>
static int valid(const cr_stock_kdk_point_t *p, const size_t *n, float d) {
    size_t i;
    if (!p || !n || !isfinite(d)) {
        return 0;
    }
    for (i = 0; i < *n; ++i) {
        if (!isfinite(p[i].x) || !isfinite(p[i].y) || !isfinite(p[i].z)) {
            return 0;
        }
    }
    return 1;
}
static float distance_xy(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    float x = b.x - a.x, y = b.y - a.y;
    volatile float yy = y * y, xx = x * x;
    return sqrtf(yy + xx);
}
static float mix(float a, float b, float t) {
    volatile float delta = b - a, step = t * delta;
    return a + step;
}
static void towards(cr_stock_kdk_point_t *a, cr_stock_kdk_point_t b, float t) {
    a->x = mix(a->x, b.x, t);
    a->y = mix(a->y, b.y, t);
    a->z = mix(a->z, b.z, t);
}
int cr_stock_path_trim_front(cr_stock_kdk_point_t *p, size_t *n, float d) {
    if (!valid(p, n, d)) {
        return 0;
    }
    while (*n > 1 && d >= 0) {
        float length = distance_xy(p[0], p[1]);
        if (!isfinite(length)) {
            return 0;
        }
        if (d < length) {
            towards(p, p[1], d / length);
            break;
        }
        d -= length;
        --*n;
        memmove(p, p + 1, *n * sizeof(*p));
    }
    return 1;
}
int cr_stock_path_trim_back(cr_stock_kdk_point_t *p, size_t *n, float d) {
    if (!valid(p, n, d)) {
        return 0;
    }
    while (*n > 1 && d >= 0) {
        float length = distance_xy(p[*n - 1], p[*n - 2]);
        if (!isfinite(length)) {
            return 0;
        }
        if (d < length) {
            towards(p + *n - 1, p[*n - 2], d / length);
            break;
        }
        d -= length;
        --*n;
    }
    return 1;
}
