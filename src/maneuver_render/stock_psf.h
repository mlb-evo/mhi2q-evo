#ifndef CR_STOCK_PSF_H
#define CR_STOCK_PSF_H
#include "map_match.h"
#include "../common/carplay_nav.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Worker-thread-only, read-only PSF60 Basic reader. Compatibility is determined
 * by file/header bounds, geometry schema and index structure, not map release
 * or file hashes. Query decoding validates blocks and canonical endpoints. All
 * buffers are bounded; unsupported files/areas never produce synthetic roads. */
typedef struct cr_stock_psf cr_stock_psf_t;
typedef struct {
    cr_map_graph_t graph;
    cr_map_edge_t *edges;
    cr_map_point_t *points;
    int32_t origin_x, origin_y;
    double ground_scale;
} cr_stock_psf_area_t;
/* Immutable style evidence; no road axes or inferred maneuver semantics. */
typedef struct {
    uint64_t route_generation, maneuver_generation, source_epoch, fix_ms;
    unsigned valid, road_class;
} cr_stock_road_style_t;
cr_stock_psf_t *cr_stock_psf_open(const char *path);
cr_stock_psf_t *cr_stock_psf_open_stock(void);
void cr_stock_psf_close(cr_stock_psf_t *);
int cr_stock_psf_project(int32_t latitude_e7, int32_t longitude_e7, int32_t *x, int32_t *y);
/* Output must be empty (free the previous area before reuse). Any failure
 * leaves no allocated graph and never exposes a partially decoded area. */
int cr_stock_psf_query(cr_stock_psf_t *, const struct cp_nav_fix *, double distance_m,
                       cr_stock_psf_area_t *);
void cr_stock_psf_area_free(cr_stock_psf_area_t *);
#ifdef __cplusplus
}
#endif
#endif
