#ifndef CR_STOCK_EXITVIEW_H
#define CR_STOCK_EXITVIEW_H
#include "stock_resources.h"
#include "stock_kdk_camera.h"
#include "stock_kdk_arrow.h"
#include "stock_material.h"
#include "../common/navigation/lane_guidance.h"
/* Recovered ordinary StraightAhead branch only. No ramp connectivity inference. */
typedef struct {
    float pitch, half_width;
    float shaft_end, tip_end, road_end;
} cr_stock_exitview_metrics_t;
int cr_stock_exitview_metrics(const cr_stock_kdk_t *, cr_stock_exitview_metrics_t *);
int cr_stock_exitview_camera(const cr_stock_kdk_t *, float center, unsigned width, unsigned height,
                             cr_stock_kdk_camera_t *);
/* Sorted distinct world-X coordinates, with preferred a subset of all. */
int cr_stock_exitview_center(const float *preferred, size_t preferred_count, const float *all,
                             size_t count, float half_width, float *center);
enum { CR_EXIT_ROAD, CR_EXIT_DASH, CR_EXIT_BORDER, CR_EXIT_TEXTURES };
enum { CR_EXIT_QUADS = CR_LANE_CAPACITY * 2 + 1 };
typedef struct {
    float xyz[18], uv[12];
    unsigned texture;
} cr_stock_exit_quad_t;
typedef struct {
    cr_stock_kdk_camera_t camera;
    cr_stock_road_properties_t road;
    cr_stock_specular_uniforms_t arrow_uniforms[CR_LANE_CAPACITY];
    cr_stock_kdk_arrow_t arrows[CR_LANE_CAPACITY];
    cr_stock_exit_quad_t quads[CR_EXIT_QUADS];
    unsigned count, quad_count;
} cr_stock_exit_scene_t;
/* Drawing-only: lane order/eligibility and recommendation mask are resolved by
 * the manager. This code consumes no phone angles, map database or owner state. */
int cr_stock_exitview_compile(const cr_stock_kdk_t *, unsigned count, unsigned recommended,
                              unsigned width, unsigned height, cr_stock_exit_scene_t *);
#endif
