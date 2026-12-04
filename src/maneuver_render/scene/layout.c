#include "scene_internal.h"

void cr_scene_key_point(cr_scene_builder_t *builder, float x, float h, float y) {
    if (builder->point_count >= CR_SCENE_MAX_KEYS) {
        builder->failed = true;
        return;
    }
    builder->points[builder->point_count][0] = x;
    builder->points[builder->point_count][1] = h;
    builder->points[builder->point_count++][2] = y;
}

static void projected_bounds(cr_scene_builder_t *builder, const float m[16], float px, float py, float b[4]) {
    int i;
    b[0] = b[1] = 1e6f;
    b[2] = b[3] = -1e6f;
    for (i = 0; i < builder->point_count; ++i) {
        float x = builder->points[i][0] - px, h = builder->points[i][1], y = builder->points[i][2] - py;
        float w = m[3] * x + m[7] * h + m[11] * y + m[15];
        if (!isfinite(w) || w <= 1e-6f) {
            builder->failed = true;
            return;
        }
        float sx = (1 + (m[0] * x + m[4] * h + m[8] * y + m[12]) / w) * (CR_SCENE_SOURCE_WIDTH * .5f);
        float sy = (1 - (m[1] * x + m[5] * h + m[9] * y + m[13]) / w) * (CR_SCENE_SOURCE_HEIGHT * .5f);
        if (!isfinite(sx) || !isfinite(sy)) {
            builder->failed = true;
            return;
        }
        if (sx < b[0])
            b[0] = sx;
        if (sy < b[1])
            b[1] = sy;
        if (sx > b[2])
            b[2] = sx;
        if (sy > b[3])
            b[3] = sy;
    }
}

/* With fixed horizontal pan, every projected frame edge is a linear
 * inequality in depth pan after multiplying by positive clip W. Intersect
 * those intervals directly; a grid over depth can miss a visible arrow head
 * and becomes expensive for dense native meshes. */
static bool constrain(float a, float b, float *lo, float *hi) {
    if (b == 0) {
        return a >= 0;
    }
    float bound = -a / b;
    if (!isfinite(bound)) {
        return false;
    }
    if (b > 0)
        *lo = fmaxf(*lo, bound);
    else
        *hi = fminf(*hi, bound);
    return *lo <= *hi;
}
void cr_scene_frame(cr_scene_builder_t *builder, float arrow_x) {
    const float frame_left = 67, frame_top = 35, frame_right = 261, frame_bottom = 172;
    const float left = 2 * frame_left / CR_SCENE_SOURCE_WIDTH - 1;
    const float right = 2 * frame_right / CR_SCENE_SOURCE_WIDTH - 1;
    const float top = 1 - 2 * frame_top / CR_SCENE_SOURCE_HEIGHT;
    const float bottom = 1 - 2 * frame_bottom / CR_SCENE_SOURCE_HEIGHT;
    float m[16], best = INFINITY;
    memcpy(m, builder->projection, sizeof(m));
    builder->framing_ok = 0;
    for (int ix = -50; ix <= 50; ++ix) {
        float px = ix * .01f, lo = -INFINITY, hi = INFINITY;
        bool feasible = true;
        for (int i = 0; i < builder->point_count && feasible; ++i) {
            float x = builder->points[i][0] - px, h = builder->points[i][1], z = builder->points[i][2];
            float q[4];
            for (int r = 0; r < 4; ++r)
                q[r] = m[r] * x + m[4 + r] * h + m[8 + r] * z + m[12 + r];
            feasible = constrain(q[3] - 1e-6f, -m[11], &lo, &hi) &&
                       constrain(q[2] + q[3], -m[10] - m[11], &lo, &hi) &&
                       constrain(q[3] - q[2], m[10] - m[11], &lo, &hi) &&
                       constrain(q[0] - left * q[3], -m[8] + left * m[11], &lo, &hi) &&
                       constrain(right * q[3] - q[0], m[8] - right * m[11], &lo, &hi) &&
                       constrain(top * q[3] - q[1], m[9] - top * m[11], &lo, &hi) &&
                       constrain(q[1] - bottom * q[3], -m[9] + bottom * m[11], &lo, &hi);
        }
        if (!feasible)
            continue;
        float py = fminf(hi, fmaxf(lo, 0));
        // Stay slightly inside an active edge to survive binary32 projection.
        if (py > 0)
            py = fminf(hi, py + .0001f);
        if (py < 0)
            py = fmaxf(lo, py - .0001f);
        float b[4];
        projected_bounds(builder, m, px, py, b);
        if (builder->failed)
            return;
        if (b[0] < frame_left - .01f || b[1] < frame_top - .01f || b[2] > frame_right + .01f ||
            b[3] > frame_bottom + .01f)
            continue;
        float cost = fabsf(px - arrow_x) * 100 + fabsf(py) * 12;
        if (cost < best) {
            best = cost;
            builder->camera_x = px;
            builder->camera_y = py;
            builder->framing_ok = 1;
            memcpy(builder->frame_bounds, b, sizeof(builder->frame_bounds));
        }
    }
    if (!builder->framing_ok) {
        builder->failed = true;
        return;
    }
}
