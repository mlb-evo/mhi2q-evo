#ifndef CR_STOCK_PSF_H
#define CR_STOCK_PSF_H
#include "map_match.h"
#include "../carplay_nav.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Worker-thread-only, read-only PSF60 Basic reader. Compatibility is determined
 * by file/header bounds, geometry schema and index structure, not map release
 * or file hashes. Query decoding validates blocks and canonical endpoints. All
 * buffers are bounded; unsupported files/areas never produce synthetic roads. */
typedef struct cr_stock_psf cr_stock_psf_t;
typedef struct cr_stock_psf_catalog cr_stock_psf_catalog_t;
/* Native count vectors, sampled at the geometric first and last subedges.
 * 255 represents missing evidence and zero is a decoded value. */
typedef struct {
    uint8_t endpoint[2][2];
    uint32_t connection[2]; /* type-3 offset in the owning geometry block, zero if absent */
} cr_stock_psf_lane_numbers_t;
enum { CR_PSF_SPLIT_LANES = 2, CR_PSF_SPLIT_BRANCHES = 2 };
/* Lane bit 0 is the physical left lane. A shared lane belongs to both
 * branches. Branch array order comes from the record, not from road angles. */
typedef struct {
    uint32_t edge_id[CR_PSF_SPLIT_BRANCHES];
    unsigned members[CR_PSF_SPLIT_BRANCHES];
} cr_stock_psf_lane_split_t;
typedef struct {
    cr_map_graph_t graph;
    cr_map_edge_t *edges;
    cr_map_point_t *points;
    int32_t origin_x, origin_y;
    double ground_scale;
    cr_stock_psf_lane_numbers_t *lane_numbers; /* same order as edges, optional */
} cr_stock_psf_area_t;
/* Immutable style evidence; no road axes or inferred maneuver semantics. */
typedef struct {
    uint64_t route_generation, maneuver_generation, source_epoch, fix_ms;
    unsigned valid, road_class;
} cr_stock_road_style_t;
cr_stock_psf_t *cr_stock_psf_open(const char *path);
/* Catalogs retain index coverage only. Geometry readers are opened on demand. */
cr_stock_psf_catalog_t *cr_stock_psf_catalog_scan(const char *const *, size_t);
cr_stock_psf_catalog_t *cr_stock_psf_catalog_scan_stock(void);
void cr_stock_psf_catalog_free(cr_stock_psf_catalog_t *);
size_t cr_stock_psf_catalog_count(const cr_stock_psf_catalog_t *);
/* Discovery is best effort: these bits report what was skipped while every
 * validated region found remains usable. */
enum {
    CR_STOCK_PSF_CATALOG_UNREADABLE = 1u << 0,
    CR_STOCK_PSF_CATALOG_ENTRY_LIMIT = 1u << 1,
    CR_STOCK_PSF_CATALOG_DEPTH_LIMIT = 1u << 2,
    CR_STOCK_PSF_CATALOG_FULL = 1u << 3,
    CR_STOCK_PSF_CATALOG_CHANGED = 1u << 4
};
unsigned cr_stock_psf_catalog_truncated(const cr_stock_psf_catalog_t *);
int cr_stock_psf_catalog_covers(const cr_stock_psf_catalog_t *, size_t, const struct cp_nav_fix *,
                                double distance_m);
int cr_stock_psf_catalog_current(const cr_stock_psf_catalog_t *, size_t);
cr_stock_psf_t *cr_stock_psf_catalog_open(const cr_stock_psf_catalog_t *, size_t);
/* Immutable opening measurements. Calls/bytes are stdio operations, not claims
 * about physical storage transfers. Query reads do not change this snapshot. */
typedef struct {
    uint64_t discovery_ms, read_ms, open_ms, allocate_ms;
    uint64_t schema_read_ms, schema_parse_ms, index_read_ms, index_parse_ms, sort_ms;
    uint64_t read_calls, read_bytes;
    size_t index_rows, index_pages;
} cr_stock_psf_open_timing_t;
void cr_stock_psf_open_timing(const cr_stock_psf_t *, cr_stock_psf_open_timing_t *);
void cr_stock_psf_close(cr_stock_psf_t *);
int cr_stock_psf_project(int32_t latitude_e7, int32_t longitude_e7, int32_t *x, int32_t *y);
/* Output must be empty (free the previous area before reuse). Any failure
 * leaves no allocated graph and never exposes a partially decoded area. */
int cr_stock_psf_query(cr_stock_psf_t *, const struct cp_nav_fix *, double distance_m,
                       cr_stock_psf_area_t *);
int cr_stock_psf_lane_split(cr_stock_psf_t *, const cr_stock_psf_area_t *, const cr_map_match_t *,
                            cr_stock_psf_lane_split_t *);
void cr_stock_psf_area_free(cr_stock_psf_area_t *);
#ifdef __cplusplus
}
#endif
#endif
