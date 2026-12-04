#ifndef CR_STOCK_KDK_CAMERA_H
#define CR_STOCK_KDK_CAMERA_H
#include "stock_resources.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float eye[3], target[3], scale;
} cr_stock_camera_pose_t;

typedef struct {
    /* Column-major, directly usable by GLES with transpose = GL_FALSE. */
    float view[16], projection[16], view_projection[16];
    /* Full inverse-transpose view for identity model, including homogeneous row. */
    float normal[16];
} cr_stock_kdk_camera_t;

/* Common native camera math with mode-resolved frustum values. No XML edits
 * or inferred defaults; the owning mode supplies its recovered defaults. */
int cr_stock_camera_build(const cr_stock_camera_pose_t *, const float up[3], unsigned width,
                          unsigned height, float angle, float near_d, float far_d,
                          cr_stock_kdk_camera_t *);
/* XML camera with absolute positive projection scale. The caller supplies world up,
 * e.g. (0,0,1) for planar KDK geometry. No automatic maneuver fitting,
 * AlternativeCameraPositions, viewport offsets or street-width scaling.
 * CameraAngle is the full vertical FOV in degrees. Failure clears output. */
int cr_stock_kdk_camera_build(const cr_stock_kdk_t *doc, const float up[3], unsigned width,
                              unsigned height, cr_stock_kdk_camera_t *out);
/* Original fixed camera expressed in the live Y-up coordinate interface.
 * Pan/yaw/dolly are presentation transforms; scale converts native units.
 * Clip/view outputs must be distinct. No popup offset or 2D blend is applied. */
int cr_stock_kdk_camera_pose(const cr_stock_kdk_t *doc, float scale, float aspect, float pan_x,
                             float pan_z, float yaw, float dolly, float clip[16], float view[16]);
int cr_stock_camera_from_presentation(const cr_stock_kdk_t *doc, float units, float pan_x,
                                      float pan_z, float yaw, cr_stock_camera_pose_t *out);
int cr_stock_kdk_camera_build_pose(const cr_stock_kdk_t *doc, const cr_stock_camera_pose_t *pose,
                                   const float up[3], unsigned width, unsigned height,
                                   cr_stock_kdk_camera_t *out);
int cr_stock_camera_pose_matrices(const cr_stock_kdk_t *doc, const cr_stock_camera_pose_t *pose,
                                  float units, float aspect, float dolly, float clip[16],
                                  float view[16]);
#ifdef __cplusplus
}
#endif
#endif
