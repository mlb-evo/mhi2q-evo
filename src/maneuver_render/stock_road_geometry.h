#ifndef CR_STOCK_ROAD_GEOMETRY_H
#define CR_STOCK_ROAD_GEOMETRY_H
#include "stock_kdk_geometry.h"
#include "maneuver.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { CR_STOCK_ROAD_DEFAULT_CLASS = 4 };
/* The current-road class may style only an unbranched straight diagram. It
 * cannot assign a class to an unverified exit, side street or roundabout. */
static inline int cr_stock_road_is_straight(const maneuver_state_t *m) {
    return m && (m->icon == ICON_APPROACH || m->icon == ICON_TURN) && m->exit_angle == 0 &&
           m->junction_angle_count == 0;
}
/* Caller retains triangles; no GL and no old pavement geometry. Axes and
 * road-network topology are inferred from the existing CarPlay maneuver data. */
typedef int (*cr_stock_road_triangle_fn)(void *context, const cr_stock_kdk_triangle_t *triangle);
int cr_stock_road_geometry(const maneuver_state_t *maneuver, const route_path_t *route,
                           cr_stock_road_triangle_fn emit, void *context);
int cr_stock_road_geometry_styled(const maneuver_state_t *, const route_path_t *,
                                  unsigned road_class, cr_stock_road_triangle_fn, void *context);
#ifdef __cplusplus
}
#endif
#endif
