#ifndef CR_STOCK_PATH_TRIM_H
#define CR_STOCK_PATH_TRIM_H
#include "stock_kdk_geometry.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Recovered P5092 polyline prefix/suffix removal (0xea0540).
 * Distance uses XY only; Z is interpolated but does not affect distance.
 * Negative distances leave points unchanged. Exhaustion retains one endpoint.
 * Count is the valid array length; no allocation. Invalid input returns 0. */
int cr_stock_path_trim_front(cr_stock_kdk_point_t *points, size_t *count, float distance);
int cr_stock_path_trim_back(cr_stock_kdk_point_t *points, size_t *count, float distance);
#ifdef __cplusplus
}
#endif
#endif
