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
#endif
