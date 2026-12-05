#include "stock_kdk_camera.h"
#include <math.h>
#include <string.h>

static int entry(const cr_stock_kdk_t *doc, const char *name, cr_stock_kdk_type_t type,
                 size_t count, float *values) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    size_t i;
    if (!e || e->type != type || e->count != count) {
        return 0;
    }
    for (i = 0; i < count; ++i) {
        if (!isfinite(e->numbers[i])) {
            return 0;
        }
        values[i] = e->numbers[i];
    }
    return 1;
}
static int normalize(float v[3]) {
    float length = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    unsigned i;
    if (!isfinite(length) || length <= 0) {
        return 0;
    }
    for (i = 0; i < 3; ++i) {
        v[i] /= length;
    }
    return 1;
}
static void cross(const float a[3], const float b[3], float v[3]) {
    v[0] = a[1] * b[2] - a[2] * b[1];
    v[1] = a[2] * b[0] - a[0] * b[2];
    v[2] = a[0] * b[1] - a[1] * b[0];
}
int cr_stock_camera_build(const cr_stock_camera_pose_t *pose, const float up[3], unsigned width,
                          unsigned height, float angle, float near_d, float far_d,
                          cr_stock_kdk_camera_t *out) {
    cr_stock_kdk_camera_t camera;
    float eye[3], target[3], forward[3], right[3], vertical[3], world_up[3];
    float tangent, half_y, half_x, depth;
    const float radians_per_degree = 0.01745329238474369f;
    unsigned i, row, col, k;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!pose || !up || !width || !height || !isfinite(pose->scale) || pose->scale <= 0 ||
        !isfinite(angle) || !isfinite(near_d) || !isfinite(far_d) || angle <= 0 || angle >= 180 ||
        near_d <= 0 || far_d <= near_d) {
        return 0;
    }
    for (i = 0; i < 3; ++i) {
        eye[i] = pose->eye[i];
        target[i] = pose->target[i];
        if (!isfinite(up[i]) || !isfinite(eye[i]) || !isfinite(target[i])) {
            return 0;
        }
        forward[i] = target[i] - eye[i];
        world_up[i] = up[i];
    }
    if (!normalize(forward) || !normalize(world_up)) {
        return 0;
    }
    cross(forward, world_up, right);
    /* Native look-at normalizes any nonzero side vector, including the
     * near-vertical midpoint of a temporal camera transition. */
    if (!normalize(right)) {
        return 0;
    }
    cross(right, forward, vertical);
    memset(&camera, 0, sizeof(camera));
    for (i = 0; i < 3; ++i) {
        camera.view[4 * i] = right[i];
        camera.view[4 * i + 1] = vertical[i];
        camera.view[4 * i + 2] = -forward[i];
        for (row = 0; row < 3; ++row) {
            camera.normal[4 * i + row] = camera.view[4 * i + row];
        }
    }
    for (i = 0; i < 3; ++i) {
        camera.view[12] -= right[i] * eye[i];
        camera.view[13] -= vertical[i] * eye[i];
        camera.view[14] += forward[i] * eye[i];
    }
    camera.view[15] = 1;
    /* Inverse-transpose view, including its homogeneous row: native 0x137ed68. */
    for (i = 0; i < 3; ++i) {
        camera.normal[4 * i + 3] = eye[i];
    }
    camera.normal[15] = 1;
    tangent = tanf((angle * radians_per_degree) * 0.5f);
    half_y = near_d * tangent;
    half_x = half_y * ((float)width / (float)height);
    depth = far_d - near_d;
    camera.projection[0] = (near_d + near_d) / (half_x + half_x);
    camera.projection[5] = (near_d + near_d) / (half_y + half_y);
    camera.projection[10] = -(far_d + near_d) / depth;
    camera.projection[14] = (-2.0f * far_d * near_d) / depth;
    camera.projection[11] = -1;
    /* Native 0xab9c48 left-multiplies the unscaled projection by
     * diag(scale, scale, 1, 1). Scale is absolute, not cumulative. */
    camera.projection[0] *= pose->scale;
    camera.projection[5] *= pose->scale;
    for (col = 0; col < 4; ++col) {
        for (row = 0; row < 4; ++row) {
            for (k = 0; k < 4; ++k) {
                camera.view_projection[4 * col + row] +=
                    camera.projection[4 * k + row] * camera.view[4 * col + k];
            }
        }
    }
    for (i = 0; i < 16; ++i) {
        if (!isfinite(camera.view[i]) || !isfinite(camera.projection[i]) ||
            !isfinite(camera.view_projection[i])) {
            return 0;
        }
    }
    *out = camera;
    return 1;
}

int cr_stock_kdk_camera_build_pose(const cr_stock_kdk_t *doc, const cr_stock_camera_pose_t *pose,
                                   const float up[3], unsigned width, unsigned height,
                                   cr_stock_kdk_camera_t *out) {
    float angle, near_d, far_d, scale;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!entry(doc, "CameraAngle", CR_STOCK_SIZE, 1, &angle) ||
        !entry(doc, "CameraNearD", CR_STOCK_FLOAT, 1, &near_d) ||
        !entry(doc, "CameraFarD", CR_STOCK_FLOAT, 1, &far_d) ||
        !entry(doc, "CameraScale", CR_STOCK_FLOAT, 1, &scale) || scale <= 0) {
        return 0;
    }
    return cr_stock_camera_build(pose, up, width, height, angle, near_d, far_d, out);
}

int cr_stock_kdk_camera_build(const cr_stock_kdk_t *doc, const float up[3], unsigned width,
                              unsigned height, cr_stock_kdk_camera_t *out) {
    cr_stock_camera_pose_t pose;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!entry(doc, "CameraPosition", CR_STOCK_POSITION, 3, pose.eye) ||
        !entry(doc, "CameraTarget", CR_STOCK_POSITION, 3, pose.target) ||
        !entry(doc, "CameraScale", CR_STOCK_FLOAT, 1, &pose.scale)) {
        return 0;
    }
    return cr_stock_kdk_camera_build_pose(doc, &pose, up, width, height, out);
}
int cr_stock_camera_from_presentation(const cr_stock_kdk_t *doc, float units, float pan_x,
                                      float pan_z, float yaw, cr_stock_camera_pose_t *out) {
    cr_stock_camera_pose_t pose;
    float c = cosf(yaw), sn = sinf(yaw);
    unsigned i;
    if (!out || !isfinite(units) || units <= 0 || !isfinite(pan_x) || !isfinite(pan_z) ||
        !isfinite(yaw) || !entry(doc, "CameraPosition", CR_STOCK_POSITION, 3, pose.eye) ||
        !entry(doc, "CameraTarget", CR_STOCK_POSITION, 3, pose.target) ||
        !entry(doc, "CameraScale", CR_STOCK_FLOAT, 1, &pose.scale) || pose.scale <= 0) {
        return 0;
    }
    for (i = 0; i < 2; ++i) {
        float *p = i ? pose.target : pose.eye, x = p[0], y = p[1];
        p[0] = c * x - sn * y + pan_x * units;
        p[1] = sn * x + c * y + pan_z * units;
        if (!isfinite(p[0]) || !isfinite(p[1])) {
            return 0;
        }
    }
    *out = pose;
    return 1;
}
int cr_stock_camera_pose_matrices(const cr_stock_kdk_t *doc, const cr_stock_camera_pose_t *pose,
                                  float units, float aspect, float dolly, float clip[16],
                                  float view[16]) {
    const float up[3] = {0, 0, 1};
    const unsigned columns[3] = {0, 2, 1};
    cr_stock_kdk_camera_t camera;
    cr_stock_camera_pose_t moved;
    float projection[16];
    unsigned row, col, k;
    if (!pose || !clip || !view || clip == view || !isfinite(units) || units <= 0 ||
        !isfinite(aspect) || aspect <= 0 || !isfinite(dolly) || dolly <= -1) {
        return 0;
    }
    moved = *pose;
    if (dolly != 0) {
        for (row = 0; row < 3; ++row) {
            moved.eye[row] = pose->target[row] + (pose->eye[row] - pose->target[row]) * (1 + dolly);
        }
    }
    if (!cr_stock_kdk_camera_build_pose(doc, &moved, up, 1, 1, &camera)) {
        return 0;
    }
    for (row = 0; row < 4; ++row) {
        for (col = 0; col < 3; ++col) {
            view[4 * col + row] = camera.view[4 * columns[col] + row];
        }
        view[12 + row] = camera.view[12 + row] / (row < 3 ? units : 1);
    }
    memcpy(projection, camera.projection, sizeof(projection));
    projection[0] /= aspect;
    projection[14] /= units;
    for (col = 0; col < 4; ++col) {
        for (row = 0; row < 4; ++row) {
            float value = 0;
            for (k = 0; k < 4; ++k) {
                value += projection[4 * k + row] * view[4 * col + k];
            }
            clip[4 * col + row] = value;
        }
    }
    for (k = 0; k < 16; ++k) {
        if (!isfinite(clip[k]) || !isfinite(view[k])) {
            return 0;
        }
    }
    return 1;
}
int cr_stock_kdk_camera_pose(const cr_stock_kdk_t *doc, float scale, float aspect, float pan_x,
                             float pan_z, float yaw, float dolly, float clip[16], float view[16]) {
    cr_stock_camera_pose_t pose;
    return cr_stock_camera_from_presentation(doc, scale, pan_x, pan_z, yaw, &pose) &&
           cr_stock_camera_pose_matrices(doc, &pose, scale, aspect, dolly, clip, view);
}
