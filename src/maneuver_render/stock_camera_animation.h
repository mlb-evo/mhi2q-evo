#ifndef CR_STOCK_CAMERA_ANIMATION_H
#define CR_STOCK_CAMERA_ANIMATION_H
#include "stock_kdk_camera.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Recovered two-camera temporal interpolation used by ordinary transitions.
 * Native path-key generation/auto-fitting is separate from these evaluators.
 * Time is wrapping monotonic uint32 milliseconds; coordinates are native. */
typedef struct {
    cr_stock_camera_pose_t from, to;
    uint32_t started_ms, duration_ms;
    int valid, active;
} cr_stock_camera_animation_t;
int cr_stock_camera_interpolate(const cr_stock_camera_pose_t *from,
                                const cr_stock_camera_pose_t *to, int32_t elapsed_ms,
                                uint32_t duration_ms, cr_stock_camera_pose_t *out);
int cr_stock_camera_animation_begin(const cr_stock_kdk_t *doc, const cr_stock_camera_pose_t *from,
                                    const cr_stock_camera_pose_t *to, uint32_t now_ms,
                                    cr_stock_camera_animation_t *out);
int cr_stock_camera_animation_sample(cr_stock_camera_animation_t *animation, uint32_t now_ms,
                                     cr_stock_camera_pose_t *out);
#ifdef __cplusplus
}
#endif
#endif
