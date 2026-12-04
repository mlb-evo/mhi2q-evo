#ifndef CR_STOCK_PSF_SCENE_H
#define CR_STOCK_PSF_SCENE_H
#include "stock_psf.h"
#include "stock_kdk_geometry.h"
#include "nav_snapshot.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { CR_PSF_SCENE_ROADS = CR_MAP_MAX_APPROACHES };
typedef struct {
    uint64_t route_generation, maneuver_generation, key, evidence_ms;
    uint32_t node_id, entry_edge_id, exit_edge_id;
    unsigned icon;
    size_t count, entrance, exit;
    cr_stock_kdk_road_t roads[CR_PSF_SCENE_ROADS];
} cr_stock_psf_scene_t;
/* Real graph axes, translated to their node and rotated by the matched incoming
 * tangent. A 140-PSF-unit crop is a local diagram policy, not a stock area API.
 * Only degree-two continuation with the same style may extend a short axis. */
int cr_stock_psf_scene_build(const cr_stock_psf_area_t *, const cr_map_match_t *,
                             const cr_nav_snapshot_t *, cr_stock_psf_scene_t *);
#ifdef __cplusplus
}
#endif
#endif
