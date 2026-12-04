#ifndef CR_STOCK_SCENE_H
#define CR_STOCK_SCENE_H
#include "stock_road.h"
#include "../../../src/maneuver_render/stock_specular.h"
#include "../../../src/maneuver_render/stock_kdk_camera.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct cr_stock_scene cr_stock_scene_t;
typedef struct {
    unsigned width, height;
    cr_stock_kdk_mesh_t road;
    cr_stock_kdk_arrow_t arrow;
    cr_stock_road_properties_t road_properties;
    cr_stock_specular_uniforms_t arrow_uniforms;
    cr_stock_kdk_camera_t camera;
} cr_stock_scene_frame_t;
/* CPU only. Own geometry, original fixed XML camera/style. Requires the
 * supported planar profile: FadeEdges=1, DrawGround=0, CameraScale=1.
 * No animation/fade controller or live CarPlay input adapter. Clears on failure. */
int cr_stock_scene_prepare(const cr_stock_kdk_t *doc, const cr_stock_kdk_road_t *roads,
                           size_t count, size_t entrance, size_t exit, const float up[3],
                           unsigned width, unsigned height, cr_stock_scene_frame_t *out);
/* Current GL context/thread only. Original two binaries loaded from root.
 * Destroys the first program if loading/creating the second fails. */
cr_stock_scene_t *cr_stock_scene_create(const char *root, cr_stock_program_binary_fn loader);
void cr_stock_scene_destroy(cr_stock_scene_t *scene);
/* Draw to the caller's currently bound, already cleared color/depth target.
 * Sets viewport, full color/depth writes, LESS depth, CCW/back-face culling,
 * depth range (0,1), alpha blend FUNC_ADD/SRC_ALPHA/ONE_MINUS_SRC_ALPHA. Disables scissor,
 * stencil and polygon offset. Road/border mesh first, then 3D arrow.
 * Does not restore state, clear or swap the target. Caller sets its next pass.
 * These are explicit fixed scene states, not full native scene scheduling. */
int cr_stock_scene_draw(cr_stock_scene_t *scene, const cr_stock_scene_frame_t *frame);
#ifdef __cplusplus
}
#endif
#endif
