#include "stock_camera_animation.h"
#include "stock_animation_time.h"
#include <limits.h>
#include <math.h>
#include <string.h>
static int finite_pose(const cr_stock_camera_pose_t *p) {
    unsigned i;
    if (!p || !isfinite(p->scale) || p->scale <= 0) {
        return 0;
    }
    for (i = 0; i < 3; ++i) {
        if (!isfinite(p->eye[i]) || !isfinite(p->target[i])) {
            return 0;
        }
    }
    return 1;
}
/* ARM VMLA rounds its product before addition. Do not let host FMA change it. */
static float mix(float a, float b, float t) {
    volatile float delta = b - a, step = delta * t;
    return a + step;
}
static float radius(const cr_stock_camera_pose_t *p) {
    float x = p->target[0] - p->eye[0], y = p->target[1] - p->eye[1], z = p->target[2] - p->eye[2];
    volatile float xx = x * x, yy = y * y, zz = z * z, xy = xx + yy;
    return sqrtf(xy + zz);
}
int cr_stock_camera_interpolate(const cr_stock_camera_pose_t *from,
                                const cr_stock_camera_pose_t *to, int32_t elapsed_ms,
                                uint32_t duration_ms, cr_stock_camera_pose_t *out) {
    cr_stock_camera_pose_t pose;
    float t, length, from_length, to_length;
    unsigned i;
    if (!out || !finite_pose(from) || !finite_pose(to) || duration_ms > INT32_MAX) {
        return 0;
    }
    t = cr_stock_animation_fraction(elapsed_ms, duration_ms);
    for (i = 0; i < 3; ++i) {
        pose.eye[i] = mix(from->eye[i], to->eye[i], t);
        pose.target[i] = mix(from->target[i], to->target[i], t);
    }
    length = radius(&pose);
    if (length != 0) {
        float ratio;
        from_length = radius(from);
        to_length = radius(to);
        ratio = mix(from_length, to_length, t) / length;
        for (i = 0; i < 3; ++i) {
            volatile float delta = pose.eye[i] - pose.target[i], step = ratio * delta;
            pose.eye[i] = pose.target[i] + step;
        }
    }
    pose.scale = mix(from->scale, to->scale, t);
    if (!finite_pose(&pose)) {
        return 0;
    }
    *out = pose;
    return 1;
}
int cr_stock_camera_animation_begin(const cr_stock_kdk_t *doc, const cr_stock_camera_pose_t *from,
                                    const cr_stock_camera_pose_t *to, uint32_t now_ms,
                                    cr_stock_camera_animation_t *out) {
    uint32_t duration_ms;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!finite_pose(from) || !finite_pose(to) || !cr_stock_animation_duration(doc, &duration_ms)) {
        return 0;
    }
    out->from = *from;
    out->to = *to;
    out->started_ms = now_ms;
    out->duration_ms = duration_ms;
    out->valid = out->active = 1;
    return 1;
}
int cr_stock_camera_animation_sample(cr_stock_camera_animation_t *a, uint32_t now_ms,
                                     cr_stock_camera_pose_t *out) {
    int32_t delta;
    if (!a || !a->valid) {
        return 0;
    }
    delta = cr_stock_animation_elapsed(a->started_ms, now_ms);
    if (!cr_stock_camera_interpolate(&a->from, &a->to, delta, a->duration_ms, out)) {
        return 0;
    }
    a->active = a->duration_ms && delta < (int32_t)a->duration_ms;
    return 1;
}
