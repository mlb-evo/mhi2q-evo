#include "stock_camera_anchor.h"
#include <math.h>
#include <float.h>
#include <string.h>

int cr_research_camera_anchor(const cr_stock_kdk_t *doc, const char *position_name, unsigned width,
                              unsigned height, const float anchor[3], float yaw, float scale,
                              cr_stock_camera_pose_t *out) {
    const float up[] = {0, 0, 1};
    const cr_stock_kdk_entry_t *position = cr_stock_kdk_find(doc, position_name);
    cr_stock_camera_pose_t pose;
    cr_stock_kdk_camera_t camera;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!anchor || !width || !height || !isfinite(scale) || scale <= 0 || yaw == FLT_MAX ||
        !position || position->type != CR_STOCK_FLOAT_ARRAY || position->count != 2 ||
        !isfinite(position->numbers[0]) || !isfinite(position->numbers[1]) ||
        !cr_stock_camera_from_presentation(doc, 1, anchor[0], anchor[1], yaw, &pose)) {
        return 0;
    }
    if (!isfinite(anchor[2])) {
        return 0;
    }
    pose.scale = scale;
    pose.eye[2] += anchor[2];
    pose.target[2] += anchor[2];
    if (!cr_stock_kdk_camera_build_pose(doc, &pose, up, width, height, &camera)) {
        return 0;
    }
    float offset_x = (position->numbers[0] - .5f) * width;
    float offset_y = (position->numbers[1] - .5f) * height;
    if (offset_x != 0 || offset_y != 0) {
        /* Native uses inverse(unscaled P*V), divides normalized X/Y by scale,
         * intersects Z=0 and divides homogeneous W. The equivalent two-plane
         * solve below avoids introducing a general-purpose inverse dependency. */
        float nx = ((width * .5f + offset_x) - width * .5f) / (width * .5f);
        float ny = ((height * .5f + offset_y) - height * .5f) / (height * .5f);
        const float *m = camera.view_projection;
        float a = m[0] - nx * m[3], b = m[4] - nx * m[7], c = m[12] - nx * m[15];
        float d = m[1] - ny * m[3], e = m[5] - ny * m[7], f = m[13] - ny * m[15];
        float determinant = a * e - b * d;
        if (!isfinite(determinant) || determinant == 0) {
            return 0;
        }
        float x = (b * f - c * e) / determinant;
        float y = (c * d - a * f) / determinant;
        float dx = x - anchor[0], dy = y - anchor[1];
        pose.eye[0] += dx;
        pose.target[0] += dx;
        pose.eye[1] += dy;
        pose.target[1] += dy;
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (!isfinite(pose.eye[i]) || !isfinite(pose.target[i])) {
            return 0;
        }
    }
    *out = pose;
    return 1;
}

int cr_research_camera_area_points(const cr_research_maneuver_area_t *area, const float matrix[16],
                                   float out[4][3]) {
    if (!area || !matrix || !out || !isfinite(area->origin[0]) || !isfinite(area->origin[1])) {
        return 0;
    }
    for (unsigned i = 0; i < 16; ++i) {
        if (!isfinite(matrix[i])) {
            return 0;
        }
    }
    /* Native converts the double origin to binary32 before adding each int32
     * vector. Preserve that order, including loss of low bits at map magnitudes. */
    float x = (float)area->origin[0], y = (float)area->origin[1];
    float ax = (float)area->first[0], ay = (float)area->first[1];
    float bx = (float)area->second[0], by = (float)area->second[1];
    float points[4][2] = {
        {x, y}, {x + ax, y + ay}, {(x + ax) + bx, (y + ay) + by}, {x + bx, y + by}};
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned r = 0; r < 3; ++r) {
            out[i][r] = matrix[r] * points[i][0] + matrix[4 + r] * points[i][1] +
                        matrix[8 + r] * 0 + matrix[12 + r];
            if (!isfinite(out[i][r])) {
                return 0;
            }
        }
    }
    return 1;
}
