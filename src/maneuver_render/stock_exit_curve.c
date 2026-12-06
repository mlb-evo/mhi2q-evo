#include "stock_exit_curve.h"
#include <math.h>
#include <string.h>
static int finite_point(cr_stock_kdk_point_t p) {
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
}
static int valid(const cr_stock_exit_curve_t *c) {
    if (!c) {
        return 0;
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (!finite_point(c->p[i]) || c->p[i].z != 0) {
            return 0;
        }
    }
    return 1;
}
static cr_stock_kdk_point_t mix(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b, float t) {
    cr_stock_kdk_point_t p = {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), 0};
    return p;
}
static float distance(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    return hypotf(b.x - a.x, b.y - a.y);
}
static int rigid(const float *m) {
    if (!m) {
        return 0;
    }
    for (unsigned i = 0; i < 16; ++i) {
        if (!isfinite(m[i])) {
            return 0;
        }
    }
    return m[2] == 0 && m[6] == 0 && m[8] == 0 && m[9] == 0 && fabsf(m[10] - 1) < .00001f &&
           m[11] == 0 && m[12] == 0 && m[13] == 0 && m[14] == 0 && m[15] == 1 &&
           fabsf(m[0] - m[5]) < .00001f && fabsf(m[1] + m[4]) < .00001f &&
           fabsf(m[0] * m[0] + m[1] * m[1] - 1) < .00001f;
}
/* EB0438: normalize both tangent directions and give each arm a fixed
 * fraction of the endpoint chord. Used by construction and terminal extension. */
int cr_stock_exit_curve_normalize(cr_stock_exit_curve_t *c) {
    const float factor = 0.390524297952652f;
    float arm = distance(c->p[0], c->p[3]) * factor;
    float first = distance(c->p[0], c->p[1]), last = distance(c->p[3], c->p[2]);
    if (!(arm > 0) || !(first > 0) || !(last > 0)) {
        return 0;
    }
    for (unsigned i = 1; i <= 2; ++i) {
        unsigned endpoint = i == 1 ? 0 : 3;
        float norm = i == 1 ? first : last;
        c->p[i].x = c->p[endpoint].x + (c->p[i].x - c->p[endpoint].x) / norm * arm;
        c->p[i].y = c->p[endpoint].y + (c->p[i].y - c->p[endpoint].y) / norm * arm;
    }
    return valid(c);
}
int cr_stock_exit_curve_build(float start, float length, float angle, float pivot_x,
                              const float parent[16], cr_stock_exit_curve_t *out) {
    cr_stock_exit_curve_t c;
    /* Original binary32 constants at 137B090/137B08C and EB05C0. */
    const float factor = 0.390524297952652f, other = 0.6094757318496704f;
    const float radians = 0.017453292519943295f;
    if (!out || !rigid(parent) || !isfinite(start) || !isfinite(length) || length <= 0 ||
        !isfinite(angle) || angle <= -180 || angle >= 720 || angle == 180 || angle == 540 ||
        !isfinite(pivot_x)) {
        return 0;
    }
    c.p[0] = (cr_stock_kdk_point_t){0, start, 0};
    c.p[1] = (cr_stock_kdk_point_t){0, start + factor * length, 0};
    c.p[2] = (cr_stock_kdk_point_t){0, start + other * length, 0};
    c.p[3] = (cr_stock_kdk_point_t){0, start + length, 0};
    float a = -angle * radians, sine = sinf(a), cosine = cosf(a);
    float pivot_y = start + length * .5f;
    for (unsigned i = 2; i < 4; ++i) {
        float x = -pivot_x, y = c.p[i].y - pivot_y;
        c.p[i].x = pivot_x + cosine * x - sine * y;
        c.p[i].y = pivot_y + sine * x + cosine * y;
    }
    for (unsigned i = 0; i < 4; ++i) {
        float x = c.p[i].x, y = c.p[i].y;
        c.p[i].x = parent[0] * x + parent[1] * y + parent[3];
        c.p[i].y = parent[4] * x + parent[5] * y + parent[7];
    }
    if (!cr_stock_exit_curve_normalize(&c)) {
        return 0;
    }
    if (!valid(&c)) {
        return 0;
    }
    *out = c;
    return 1;
}
int cr_stock_exit_curve_end_frame(const cr_stock_exit_curve_t *c, float out[16]) {
    if (!out || !valid(c)) {
        return 0;
    }
    float n = distance(c->p[2], c->p[3]);
    if (!(n > 0) || !isfinite(n)) {
        return 0;
    }
    float x = (c->p[3].x - c->p[2].x) / n, y = (c->p[3].y - c->p[2].y) / n;
    float frame[16] = {y, x, 0, c->p[3].x, -x, y, 0, c->p[3].y, 0, 0, 1, 0, 0, 0, 0, 1};
    memcpy(out, frame, sizeof(frame));
    return 1;
}
int cr_stock_exit_curve_split(const cr_stock_exit_curve_t *c, float t, cr_stock_exit_curve_t *left,
                              cr_stock_exit_curve_t *right) {
    if (!left || !right || left == right || !valid(c) || !isfinite(t) || t < 0 || t > 1) {
        return 0;
    }
    cr_stock_kdk_point_t a = mix(c->p[0], c->p[1], t), b = mix(c->p[1], c->p[2], t),
                         d = mix(c->p[2], c->p[3], t), e = mix(a, b, t), f = mix(b, d, t),
                         p = mix(e, f, t);
    cr_stock_exit_curve_t l = {{c->p[0], a, e, p}}, r = {{p, f, d, c->p[3]}};
    if (!valid(&l) || !valid(&r)) {
        return 0;
    }
    *left = l;
    *right = r;
    return 1;
}
/* Distance to the finite chord, including controls outside its endpoints. */
static float chord_distance(cr_stock_kdk_point_t p, cr_stock_kdk_point_t a,
                            cr_stock_kdk_point_t b) {
    float x = b.x - a.x, y = b.y - a.y, n = x * x + y * y;
    if (!isfinite(n)) {
        return INFINITY;
    }
    if (n == 0) {
        return distance(p, a);
    }
    float t = ((p.x - a.x) * x + (p.y - a.y) * y) / n;
    if (!isfinite(t)) {
        return INFINITY;
    }
    return distance(p, mix(a, b, fmaxf(0, fminf(1, t))));
}
static int sample(const cr_stock_exit_curve_t *c, float tolerance, unsigned depth,
                  cr_stock_kdk_path_t *out) {
    float d =
        fmaxf(chord_distance(c->p[1], c->p[0], c->p[3]), chord_distance(c->p[2], c->p[0], c->p[3]));
    if (isfinite(d) && d <= tolerance) {
        if (out->count == CR_STOCK_KDK_MAX_POINTS ||
            !(distance(out->points[out->count - 1], c->p[3]) > 0)) {
            return 0;
        }
        out->points[out->count++] = c->p[3];
        return 1;
    }
    cr_stock_exit_curve_t l, r;
    if (depth == 16 || !cr_stock_exit_curve_split(c, .5f, &l, &r)) {
        return 0;
    }
    return sample(&l, tolerance, depth + 1, out) && sample(&r, tolerance, depth + 1, out);
}
int cr_stock_exit_curve_sample(const cr_stock_exit_curve_t *c, float tolerance,
                               cr_stock_kdk_path_t *out) {
    cr_stock_kdk_path_t result = {0};
    if (!out || !valid(c) || !isfinite(tolerance) || tolerance <= 0) {
        return 0;
    }
    result.points[result.count++] = c->p[0];
    if (!sample(c, tolerance, 0, &result)) {
        return 0;
    }
    *out = result;
    return 1;
}

int cr_stock_exit_curve_chain(const cr_stock_exit_segment_t *segments, size_t count,
                              const float parent[16], float tolerance, cr_stock_kdk_path_t *out) {
    cr_stock_kdk_path_t result = {0};
    float frame[16];
    if (!segments || !out || !count || count >= CR_STOCK_KDK_MAX_POINTS || !rigid(parent)) {
        return 0;
    }
    memcpy(frame, parent, sizeof(frame));
    for (size_t i = 0; i < count; ++i) {
        cr_stock_exit_curve_t c;
        cr_stock_kdk_path_t part;
        if (!cr_stock_exit_curve_build(0, segments[i].length, segments[i].angle,
                                       segments[i].pivot_x, frame, &c) ||
            !cr_stock_exit_curve_sample(&c, tolerance, &part) ||
            !cr_stock_exit_curve_end_frame(&c, frame)) {
            return 0;
        }
        size_t first = i ? 1 : 0;
        if (part.count - first > CR_STOCK_KDK_MAX_POINTS - result.count) {
            return 0;
        }
        memcpy(result.points + result.count, part.points + first,
               (part.count - first) * sizeof(part.points[0]));
        result.count += part.count - first;
    }
    *out = result;
    return 1;
}
static int native_sample(const cr_stock_exit_curve_t *c, unsigned levels,
                         cr_stock_kdk_path_t *out) {
    if (!levels) {
        if (out->count == CR_STOCK_KDK_MAX_POINTS) {
            return 0;
        }
        out->points[out->count++] = c->p[3];
        return 1;
    }
    cr_stock_exit_curve_t l, r;
    return cr_stock_exit_curve_split(c, .5f, &l, &r) && native_sample(&l, levels - 1, out) &&
           native_sample(&r, levels - 1, out);
}
int cr_stock_exit_curve_native_sample(const cr_stock_exit_curve_t *c, unsigned depth,
                                      cr_stock_kdk_path_t *out) {
    cr_stock_kdk_path_t result = {0};
    if (!out || !valid(c) ||
        (depth != CR_EXIT_CURVE_STRAIGHT_DEPTH && depth != CR_EXIT_CURVE_BEND_DEPTH)) {
        return 0;
    }
    result.points[result.count++] = c->p[0];
    if (!native_sample(c, depth ? depth + 1 : 0, &result)) {
        return 0;
    }
    *out = result;
    return 1;
}
int cr_stock_exit_curve_native_length(const cr_stock_exit_curve_t *c, unsigned depth, float *out) {
    cr_stock_kdk_path_t path;
    float result = 0;
    if (!out || !cr_stock_exit_curve_native_sample(c, depth, &path)) {
        return 0;
    }
    for (size_t i = 1; i < path.count; ++i) {
        float x = path.points[i].x - path.points[i - 1].x;
        float y = path.points[i].y - path.points[i - 1].y;
        result += sqrtf(x * x + y * y);
    }
    if (!isfinite(result) || result <= 0) {
        return 0;
    }
    *out = result;
    return 1;
}
int cr_stock_exit_curve_arrow_cut(const cr_stock_exit_curve_t *c, unsigned depth,
                                  float nominal_length, float length, float head_length,
                                  cr_stock_exit_curve_arrow_t *out) {
    cr_stock_exit_curve_arrow_t result;
    cr_stock_exit_curve_t remainder, unused;
    float remaining;
    if (!out || !isfinite(nominal_length) || !isfinite(length) || !isfinite(head_length) ||
        nominal_length <= 0 || length <= 0 || length >= nominal_length || head_length <= 0 ||
        !cr_stock_exit_curve_split(c, length / nominal_length, &result.shaft, &remainder) ||
        !cr_stock_exit_curve_native_length(&remainder, depth, &remaining)) {
        return 0;
    }
    if (remaining >= head_length) {
        if (!cr_stock_exit_curve_split(&remainder, head_length / remaining, &result.head,
                                       &unused)) {
            return 0;
        }
    } else {
        result.head = remainder;
        float norm = distance(remainder.p[2], remainder.p[3]);
        if (!(norm > 0) || !isfinite(norm)) {
            return 0;
        }
        float dx = (remainder.p[3].x - remainder.p[2].x) / norm;
        float dy = (remainder.p[3].y - remainder.p[2].y) / norm;
        float extra = head_length - remaining;
        for (unsigned i = 2; i < 4; ++i) {
            result.head.p[i].x += extra * dx;
            result.head.p[i].y += extra * dy;
        }
        if (!cr_stock_exit_curve_normalize(&result.head)) {
            return 0;
        }
    }
    if (!valid(&result.head)) {
        return 0;
    }
    *out = result;
    return 1;
}
