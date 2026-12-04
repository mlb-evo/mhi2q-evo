/*
 * OpenGL rendering -- shared between macOS and QNX.
 * Uses GLES2-compatible subset (shaders, no fixed-function).
 *
 * Copyright (c) 2026 LuKa (@LuKa_dev)
 */

#ifndef CR_RENDER_H
#define CR_RENDER_H

#include <stdint.h>
#include "../common/navigation/exit_topology.h"
#include "../common/navigation/stock_psf_scene.h"
#include "visible_area.h"
#include "stock_kdk_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RENDER_MAT_GENERIC_SOLID = 0,
    RENDER_MAT_ROAD_ASPHALT,
    RENDER_MAT_ROUTE_ACTIVE,
    RENDER_MAT_COUNT
} render_material_t;

/* Initialize GL state (shaders, default textures).
 * Call after platform_init(). Returns 0 on success. */
int render_init(int fb_width, int fb_height);

/* Begin frame -- clear screen. */
void render_begin_frame(void);
/* Manager-resolved ordinary branch memberships, per visual-slot cache. */
void render_exitview(const cp_exit_lane_fan_t *, const cr_stock_psf_scene_t *, unsigned slot);

/* End frame (no-op, swap is done by platform). */
void render_end_frame(void);
/* False if original-program input preparation or draw failed this frame. */
int render_frame_succeeded(void);
void render_geometry_failed(void);
/* Prepared KDK pavement triangles, with original RGB. Mask pass only. */
void render_stock_road_triangles(const float *xy, unsigned vertices, const float rgba[4]);

/* Cleanup GL resources. */
void render_shutdown(void);

/* Update viewport (call on resize). */
void render_set_viewport(int fb_width, int fb_height);

/* Thick line segment (rendered as quad). */
void render_thick_line(float x0, float y0, float x1, float y1, float thickness, float r, float g,
                       float b, float a);

/* Filled circle. */
void render_disc(float cx, float cy, float radius, int segments, float r, float g, float b,
                 float a);

/* Debug grid: colored checkerboard + red popup crop outline. */
void render_set_debug_grid(int on);
void render_debug_grid(void);

/* Full native pose is the sole live camera input. */
void render_set_camera_pose(const cr_stock_camera_pose_t *pose);
uint32_t render_clock_ms(void);

/* Rotate the directional light basis around the maneuver plane. */

/* Recompute camera-dependent matrices/uniforms for the current frame. */
void render_sync_camera(void);
/* Pure settled projection for scene compilation; does not move the live camera. */
void render_get_layout_matrix(float out[16]);
void render_build_layout_matrix(float out[16], float aspect);
/* Animated camera dolly plus source-pixel lens shift, additive to native travel. */
void render_set_content_framing(float x, float y, float dolly);
void render_reset_content_offset(void);
void render_build_framing_matrix(float out[16], float aspect, float dolly);

/* Select the shading preset used by subsequent 3D geometry draws. */
void render_set_material(render_material_t material);

/* Returns 1 if a transition animation is in progress. */
int render_is_animating(void);

/* Set global opacity (0.0=invisible, 1.0=fully opaque). For fade-in. */
void render_set_global_alpha(float alpha);
float render_get_global_alpha(void);

/* Source-pixel viewport (same rectangle the VC crops). Returns 1 if changed. */
int render_set_visible_area(int x, int y, int w, int h);
void render_get_visible_area(cr_rect_t *current, cr_rect_t *target);
/* Screen-space panel pass, source pixels with top-left origin. Independent of
 * camera travel and route opacity; clipped to the supplied rectangle. */
void render_begin_overlay(cr_rect_t clip);
void render_overlay_mesh(const float *xy, int count, float x, float y, float r, float g, float b,
                         float a);
/* Destination RGBA attenuation in the overlay pass, before drawing the row. */
void render_overlay_cutout(cr_rect_t area, float feather_x, float feather_y, float alpha);
void render_end_overlay(void);
/* ================================================================
 * Single-FBO painter's algorithm mask rendering API
 *
 * 2 mask FBOs rendered in flat 2D (no lighting, no perspective):
 *   ROAD  -- white outline first, grey fill on top (painter's algorithm)
 *   ROUTE -- blue active route
 *
 * Compositing applies materials and perspective (no subtraction).
 * ================================================================ */

/* Mask rendering passes */
void render_begin_outline_mask(void); /* bind ROAD FBO, ortho 2D, flat white */
void render_end_outline_mask(void);

/* Optional backward road fade in local maneuver coordinates. span=0 disables. */
void render_set_mask_entry_fade(float start, float span);
/* Flat-mask alpha rises from 0 to 1 along a unit local direction over span.
 * span=0 disables; usable for any road end without subdividing its mesh. */
void render_set_mask_direction_fade(float x, float y, float dx, float dy, float span);

void render_select_road_fbo(int idx); /* select road FBO slot (0=current, 1=next) */

/* Composite masks -> screen with materials and perspective */
void render_composite(void);

/* Reset depth buffer + z-bias (call between independent composite passes). */
void render_reset_depth(void);

/* Mark masks as needing re-render (call on maneuver state change) */
void render_invalidate_masks(void);

/* Apply/remove a 2D rigid transform for mask rendering (second maneuver). */
void render_push_mask_transform(float tx, float ty, float cos_r, float sin_r);
void render_pop_mask_transform(void);

/* Returns 1 if masks need re-rendering */
int render_masks_dirty(void);

/* ================================================================
 * Original arrival bitmap API
 * ================================================================ */

/* Decode/upload all original BitmapStacker arrivals after render_init(). */
int render_load_stock_arrivals(void);

/* Draw unchanged center/left/right arrival artwork at its XML pixel layout. */
void render_sprite_arrival(int direction);

/* ================================================================
 * Vertex buffer -- exposed for route_path.c mesh drawing
 * ================================================================ */

void vb_reset(void);
void vb_v(float x, float y, float z, float nx, float ny, float nz);
void vb_route_coverage_v(float x, float y, float z, float nx, float ny, float nz, float coverage);
/* Preclipped receiver triangles: pos(3), signed edge distance/height gap/onset fade(3). */
void vb_quad(float x0, float y0, float z0, float x1, float y1, float z1, float x2, float y2,
             float z2, float x3, float y3, float z3, float nx, float ny, float nz);
void vb_flush(float r, float g, float b, float a);

#ifdef __cplusplus
}
#endif

#endif /* CR_RENDER_H */
