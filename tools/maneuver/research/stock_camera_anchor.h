#ifndef CR_RESEARCH_CAMERA_ANCHOR_H
#define CR_RESEARCH_CAMERA_ANCHOR_H
#include "../../../src/maneuver_render/stock_kdk_camera.h"
/* Explicit anchor and finite yaw are caller fixtures, not inferred maneuver
 * semantics. The selected position and camera properties come from XML.
 * Native unprojection intersects the world Z=0 plane for the extra translation. */
int cr_research_camera_anchor(const cr_stock_kdk_t *doc, const char *position_name, unsigned width,
                              unsigned height, const float anchor[3], float yaw, float scale,
                              cr_stock_camera_pose_t *out);
/* Observed area fields, not a public PSF format or a CarPlay input contract. */
typedef struct {
    double origin[2];
    int32_t first[2], second[2];
} cr_research_maneuver_area_t;
int cr_research_camera_area_points(const cr_research_maneuver_area_t *area, const float matrix[16],
                                   float out[4][3]);
#endif
