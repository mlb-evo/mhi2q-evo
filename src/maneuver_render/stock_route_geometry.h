#ifndef CR_STOCK_ROUTE_GEOMETRY_H
#define CR_STOCK_ROUTE_GEOMETRY_H
#include "route_path.h"
#ifdef __cplusplus
extern "C" {
#endif
float cr_stock_route_head_length(float width);
float cr_stock_route_min_radius(void);
float cr_stock_route_base_y(void);
float cr_stock_route_top_y(void);
int cr_stock_route_mesh(const route_path_t *path, route_mesh_t *out, float base_y, float top_y,
                        float start, float end, int cap_start, int cap_end, int tip,
                        float first_lift, float second_lift, float restart);
#ifdef __cplusplus
}
#endif
#endif
