#include "stock_camera_scale_fit.h"
#include "stock_camera_anchor.h"
#include <math.h>
#include <string.h>

/* Native initializes a counter to 49 and checks it after each next-scale update. */
enum { CR_RESEARCH_FIT_UPDATES = 50 };
static void set_scale(cr_research_camera_fit_t *out, float value) {
    out->scale = value;
    out->scales[out->count++] = value;
}
static int inside(const cr_stock_kdk_camera_t *camera, float scale, unsigned width, unsigned height,
                  const cr_stock_kdk_entry_t *boundary, const float (*points)[3], unsigned count,
                  int check_depth) {
    const float *m = camera->view_projection;
    float scaled[16];
    memcpy(scaled, m, sizeof(scaled));
    for (unsigned i = 0; i < 4; ++i) {
        scaled[4 * i] *= scale;
        scaled[4 * i + 1] *= scale;
    }
    for (unsigned i = count; i; --i) {
        const float *p = points[i - 1];
        float clip[4];
        for (unsigned r = 0; r < 4; ++r) {
            clip[r] =
                scaled[r] * p[0] + scaled[4 + r] * p[1] + scaled[8 + r] * p[2] + scaled[12 + r];
        }
        /* Native fitting projection divides by clip Z (0xab18e4), not W.
         * Zero Z leaves input coordinates unchanged. The optional anchor
         * branch, excluded here, also examines this returned Z. */
        if (check_depth && clip[2] <= 0) {
            return -1;
        }
        float x = p[0], y = p[1];
        if (clip[2] != 0) {
            float half_w = width * .5f, half_h = height * .5f;
            x = half_w + (half_w * clip[0]) / clip[2];
            y = half_h + (-half_h * clip[1]) / clip[2];
        }
        unsigned vertices = (unsigned)boundary->count / 2;
        for (unsigned edge = 0; edge < vertices; ++edge) {
            unsigned next = (edge + 1) % vertices;
            float x0 = boundary->numbers[2 * edge] * width;
            float y0 = boundary->numbers[2 * edge + 1] * height;
            float dx = boundary->numbers[2 * next] * width - x0;
            float dy = boundary->numbers[2 * next + 1] * height - y0;
            /* Preserve native y-negation and multiply/subtract order. */
            float a = (-y - -y0) * dx;
            float b = (x - x0) * -dy;
            if (!(a >= b)) {
                return 0;
            }
        }
    }
    return 1;
}
static int camera_fit(const cr_stock_kdk_t *doc, const char *boundary_name, const char *range_name,
                      unsigned width, unsigned height, const float (*points)[3], unsigned count,
                      int clamp, const char *position_name, const float anchor[3], float yaw,
                      cr_research_camera_fit_t *out) {
    const float up[] = {0, 0, 1};
    cr_stock_kdk_camera_t camera;
    cr_stock_camera_pose_t pose;
    const cr_stock_kdk_entry_t *boundary = cr_stock_kdk_find(doc, boundary_name);
    const cr_stock_kdk_entry_t *range = cr_stock_kdk_find(doc, range_name);
    const cr_stock_kdk_entry_t *initial = cr_stock_kdk_find(doc, "CameraScale");
    const cr_stock_kdk_entry_t *relative = cr_stock_kdk_find(doc, "BoundariesRelativeToFreeArea");
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!boundary || boundary->type != CR_STOCK_POINTS_2D || boundary->count < 6 ||
        boundary->count % 2 || !range || range->type != CR_STOCK_FLOAT_ARRAY || range->count != 2 ||
        !initial || initial->type != CR_STOCK_FLOAT || initial->count != 1 || !relative ||
        relative->type != CR_STOCK_BOOL || relative->count != 1 || relative->numbers[0] != 0 ||
        !isfinite(range->numbers[0]) || !isfinite(range->numbers[1]) || range->numbers[0] <= 0 ||
        range->numbers[1] < range->numbers[0] || !isfinite(initial->numbers[0]) ||
        initial->numbers[0] <= 0 || (count && !points) ||
        !cr_stock_camera_from_presentation(doc, 1, 0, 0, 0, &pose)) {
        return 0;
    }
    for (unsigned i = 0; i < boundary->count; ++i) {
        if (!isfinite(boundary->numbers[i])) {
            return 0;
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        for (unsigned k = 0; k < 3; ++k) {
            if (!isfinite(points[i][k])) {
                return 0;
            }
        }
    }
    /* Construct the unscaled base directly, matching native projection setup;
     * all trial scales (including the initial one) then come from XML inputs. */
    pose.scale = 1;
    if (!cr_stock_kdk_camera_build_pose(doc, &pose, up, width, height, &camera)) {
        return 0;
    }
    float low = range->numbers[0], high = range->numbers[1];
    float scale = initial->numbers[0], step = 0;
    int anchor_active = anchor != NULL;
    set_scale(out, scale);
    for (unsigned trial = 0; trial < CR_RESEARCH_FIT_UPDATES; ++trial) {
        float project_scale = scale;
        if (anchor_active) {
            if (!cr_research_camera_anchor(doc, position_name, width, height, anchor, yaw, scale,
                                           &pose) ||
                !cr_stock_kdk_camera_build_pose(doc, &pose, up, width, height, &camera)) {
                return 0;
            }
            project_scale = 1;
        }
        int fits =
            inside(&camera, project_scale, width, height, boundary, points, count, anchor_active);
        if (fits < 0) {
            /* Native 0xac59c0 restores the initial scale, centers the anchor,
             * disables optional positioning and restarts its bounded search. */
            if (!cr_stock_camera_from_presentation(doc, 1, anchor[0], anchor[1], yaw, &pose)) {
                return 0;
            }
            pose.eye[2] += anchor[2];
            pose.target[2] += anchor[2];
            pose.scale = 1;
            if (!cr_stock_kdk_camera_build_pose(doc, &pose, up, width, height, &camera)) {
                return 0;
            }
            scale = initial->numbers[0];
            step = 0;
            anchor_active = 0;
            set_scale(out, scale);
            trial = (unsigned)-1;
            continue;
        }
        if (fits) {
            if (step < 0) {
                step *= -.5f;
            } else if (step == 0 || scale + step > high) {
                if (step != 0 && scale >= high) {
                    scale = high + 1;
                    break;
                }
                step = (high - scale) * .5f;
            }
        } else {
            if (scale < low) {
                break;
            }
            if (step > 0) {
                step *= -.5f;
            } else if (step == 0) {
                step = (low - scale) * .5f;
            } else if (scale + step < low) {
                if (scale <= low) {
                    scale = low - 1;
                    break;
                }
                step = (scale - low) * -.5f;
            }
        }
        scale += step;
        set_scale(out, scale);
    }
    /* Native return distinguishes failure below minimum. Above-maximum
     * fallback still returns true, even when the scale resets to XML default. */
    out->accepted = scale >= low;
    if (scale < low || scale > high) {
        scale = clamp ? fminf(high, fmaxf(low, scale)) : initial->numbers[0];
        if (clamp) {
            out->accepted = 1;
        }
        set_scale(out, scale);
    }
    if (anchor) {
        if (anchor_active) {
            if (!cr_research_camera_anchor(doc, position_name, width, height, anchor, yaw,
                                           out->scale, &out->pose)) {
                return 0;
            }
        } else {
            out->pose = pose;
            out->pose.scale = out->scale;
        }
    }
    return 1;
}

int cr_research_camera_scale_fit(const cr_stock_kdk_t *doc, const char *boundary_name,
                                 const char *range_name, unsigned width, unsigned height,
                                 const float (*points)[3], unsigned count, int clamp,
                                 cr_research_camera_fit_t *out) {
    return camera_fit(doc, boundary_name, range_name, width, height, points, count, clamp, NULL,
                      NULL, 0, out);
}
int cr_research_camera_anchor_fit(const cr_stock_kdk_t *doc, const char *boundary_name,
                                  const char *range_name, const char *position_name, unsigned width,
                                  unsigned height, const float (*points)[3], unsigned count,
                                  int clamp, const float anchor[3], float yaw,
                                  cr_research_camera_fit_t *out) {
    if (!anchor) {
        return 0;
    }
    return camera_fit(doc, boundary_name, range_name, width, height, points, count, clamp,
                      position_name, anchor, yaw, out);
}
