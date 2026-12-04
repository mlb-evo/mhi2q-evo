#ifndef CR_RESEARCH_CAMERA_SCALE_FIT_H
#define CR_RESEARCH_CAMERA_SCALE_FIT_H
#include "../../../src/maneuver_render/stock_kdk_camera.h"
typedef struct {
    int accepted;
    float scale;
    float scales[128];
    unsigned count;
    cr_stock_camera_pose_t pose;
} cr_research_camera_fit_t;
/* Explicit XML entries and caller XYZ points. The first API disables anchor
 * positioning, the second reconstructs the finite-heading anchor branch. No
 * maneuver classification, point extraction or free-area transform is inferred. */
int cr_research_camera_scale_fit(const cr_stock_kdk_t *doc, const char *boundary_name,
                                 const char *range_name, unsigned width, unsigned height,
                                 const float (*points)[3], unsigned count, int clamp,
                                 cr_research_camera_fit_t *out);
/* Joint explicit-anchor branch; still no native classifier or point selection. */
int cr_research_camera_anchor_fit(const cr_stock_kdk_t *doc, const char *boundary_name,
                                  const char *range_name, const char *position_name, unsigned width,
                                  unsigned height, const float (*points)[3], unsigned count,
                                  int clamp, const float anchor[3], float yaw,
                                  cr_research_camera_fit_t *out);
#endif
