#include "stock_exitview.h"
#include "stock_exit_curve.h"
#include "stock_exit_axis.h"
#include <math.h>
#include <string.h>
static int scalar(const cr_stock_kdk_t *doc, const char *name, cr_stock_kdk_type_t type, float *v) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!e || e->type != type || e->count != 1 || !isfinite(e->numbers[0])) {
        return 0;
    }
    *v = e->numbers[0];
    return 1;
}
int cr_stock_exitview_metrics(const cr_stock_kdk_t *doc, cr_stock_exitview_metrics_t *out) {
    const float scale = 1; /* Sole embedded profile; native config default. */
    float lane, border, guard, rails, visible, entrance, shoulder, ramp, arrow, head;
    cr_stock_exit_axis_t axis;
    cr_stock_exit_curve_arrow_t cut;
    float parent[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!isfinite(scale) || scale <= 0 || !scalar(doc, "LaneWidth", CR_STOCK_SIZE, &lane) ||
        !scalar(doc, "BorderMarkingWidth", CR_STOCK_SIZE, &border) ||
        !scalar(doc, "GuardRailWidth", CR_STOCK_SIZE, &guard) ||
        !scalar(doc, "GuardRails", CR_STOCK_VISIBILITY, &rails) ||
        !scalar(doc, "NumberOfVisibleLanes", CR_STOCK_SIZE, &visible) ||
        !scalar(doc, "EntranceLength", CR_STOCK_SIZE, &entrance) ||
        !scalar(doc, "Shoulder1Length", CR_STOCK_SIZE, &shoulder) ||
        !scalar(doc, "Ramp1Length", CR_STOCK_SIZE, &ramp) ||
        !scalar(doc, "ArrowLength", CR_STOCK_SIZE, &arrow) ||
        !scalar(doc, "ArrowHeadLength", CR_STOCK_SIZE, &head)) {
        return 0;
    }
    parent[7] = entrance + shoulder + ramp;
    if (lane <= 0 || border < 0 || guard < 0 || visible < 1 ||
        !cr_stock_exit_axis_single(doc, 0, parent, &axis) ||
        !cr_stock_exit_curve_arrow_cut(&axis.segments[0].curve, axis.segments[0].depth,
                                       axis.segments[0].nominal_length, arrow, scale * head,
                                       &cut)) {
        return 0;
    }
    out->shaft_end = cut.shaft.p[3].y;
    out->tip_end = cut.head.p[3].y;
    out->road_end = axis.segments[axis.count - 1].curve.p[3].y;
    out->pitch = lane + scale * (2 * border + (rails ? guard : 0));
    out->half_width = (visible - 1) * .5f * out->pitch;
    return isfinite(out->tip_end) && isfinite(out->half_width);
}
static int sorted(const float *p, size_t n) {
    if (n && !p) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        if (!isfinite(p[i]) || (i && p[i] <= p[i - 1])) {
            return 0;
        }
    }
    return 1;
}
int cr_stock_exitview_center(const float *preferred, size_t n, const float *all, size_t count,
                             float w, float *out) {
    float c = 0;
    if (!out || !isfinite(w) || w < 0 || !sorted(preferred, n) || !sorted(all, count)) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        size_t j = 0;
        while (j < count && all[j] != preferred[i]) {
            ++j;
        }
        if (j == count) {
            return 0;
        }
    }
    const float *p = n ? preferred : all;
    size_t total = n ? n : count;
    for (size_t i = 0; i < total; ++i) {
        c += p[i];
    }
    if (total) {
        c /= total;
    }
    if (n && preferred[n - 1] - preferred[0] < 2 * w) {
        float left = c - w, right = c + w;
        float outside_left = left - all[0], outside_right = all[count - 1] - right;
        float slack_left = preferred[0] - left, slack_right = right - preferred[n - 1];
        if (outside_left > 0 && outside_right > 0) {
            if (outside_left + outside_right < slack_left + slack_right) {
                c += outside_right - outside_left;
            } else if (outside_left < outside_right) {
                c -= slack_left;
            } else if (outside_left > outside_right) {
                c += slack_right;
            }
        } else if (outside_left > 0) {
            c -= fminf(outside_left, slack_left);
        } else if (outside_right > 0) {
            c += fminf(outside_right, slack_right);
        }
    }
    *out = c;
    return isfinite(c);
}

int cr_stock_exitview_camera(const cr_stock_kdk_t *doc, float center, unsigned width,
                             unsigned height, cr_stock_kdk_camera_t *out) {
    const cr_stock_kdk_entry_t *eye = cr_stock_kdk_find(doc, "CameraPosition");
    const cr_stock_kdk_entry_t *target = cr_stock_kdk_find(doc, "CameraTarget");
    const float up[3] = {0, 0, 1};
    /* Common OEM config initializer EB1988; these fields are absent from EVX. */
    const float near_distance = 40, far_distance = 1000, projection_scale = 1;
    float angle;
    cr_stock_camera_pose_t pose;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!isfinite(center) || !eye || !target || eye->type != CR_STOCK_POSITION ||
        target->type != CR_STOCK_POSITION || eye->count != 3 || target->count != 3 ||
        !scalar(doc, "CameraAngle", CR_STOCK_SIZE, &angle)) {
        return 0;
    }
    memcpy(pose.eye, eye->numbers, sizeof(pose.eye));
    memcpy(pose.target, target->numbers, sizeof(pose.target));
    pose.eye[0] += center;
    pose.target[0] += center;
    pose.scale = projection_scale;
    return cr_stock_camera_build(&pose, up, width, height, angle, near_distance, far_distance, out);
}
