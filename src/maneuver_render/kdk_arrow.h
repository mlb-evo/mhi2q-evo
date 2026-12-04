#ifndef CR_KDK_ARROW_H
#define CR_KDK_ARROW_H

#include "route_path.h"

/* Fixed prototype proportions from the reviewed P5092 KDK profile. These are
 * model dimensions; the native bevel contour itself has not been reproduced. */
#define CR_KDK_SHAFT_WIDTH 0.14f
#define CR_KDK_HEAD_WIDTH (CR_KDK_SHAFT_WIDTH * 2.0f)
#define CR_KDK_HEAD_LENGTH (CR_KDK_SHAFT_WIDTH * 3.5f)
#define CR_KDK_BODY_HEIGHT (CR_KDK_SHAFT_WIDTH / 3.0f)
#define CR_KDK_BASE_HEIGHT (CR_KDK_SHAFT_WIDTH / 6.0f)
#define CR_KDK_BEVEL_RADIUS (CR_KDK_SHAFT_WIDTH / 12.0f)

/* Bounded geometry policy, not a wire-format limit. Larger or intersecting
 * contours fail instead of producing a truncated/invalid mesh. */
#define CR_KDK_MAX_PATH_POINTS 128

#ifdef __cplusplus
extern "C" {
#endif

/* Render-thread prototype: takes an already densified centerline, extends its
 * last tangent with a head and emits one closed solid with an upper chamfer.
 * No GL, timers, firmware objects, logger or allocation are needed. Coordinates
 * use the existing renderer's x/height/z convention. Input distances must start
 * at zero and increase with the centerline. Progress tags follow that traversal,
 * including the head, rather than a nearest spatial point at crossings.
 * Returns 1 on success; on failure mesh.valid/vert_count are zero.
 * Not yet selected by the live route/camera/transition engine. */
int cr_kdk_arrow_build(const route_path_t *path, route_mesh_t *mesh);

#ifdef __cplusplus
}
#endif
#endif
