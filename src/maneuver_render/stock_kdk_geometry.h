#ifndef CR_STOCK_KDK_GEOMETRY_H
#define CR_STOCK_KDK_GEOMETRY_H
#include "stock_resources.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CR_STOCK_KDK_ROAD_CLASSES = 7,
    CR_STOCK_KDK_MAX_ROADS = 20,
    CR_STOCK_KDK_MAX_POINTS = 128,
    CR_STOCK_KDK_MAX_TRIANGLES = 280,
    CR_STOCK_KDK_SIDE_COUNT = 4
};
typedef struct {
    float x, y, z;
} cr_stock_kdk_point_t;
typedef struct {
    size_t count;
    cr_stock_kdk_point_t points[CR_STOCK_KDK_MAX_POINTS];
} cr_stock_kdk_path_t;
typedef struct {
    cr_stock_kdk_point_t p[3];
    uint32_t color;
} cr_stock_kdk_triangle_t;
typedef struct {
    size_t count;
    cr_stock_kdk_triangle_t triangles[CR_STOCK_KDK_MAX_TRIANGLES];
} cr_stock_kdk_mesh_t;
typedef enum {
    CR_STOCK_KDK_INNER_LEFT,
    CR_STOCK_KDK_INNER_RIGHT,
    CR_STOCK_KDK_OUTER_LEFT,
    CR_STOCK_KDK_OUTER_RIGHT
} cr_stock_kdk_side_t;
typedef struct {
    cr_stock_kdk_path_t axis;
    unsigned road_class, lane_count;
} cr_stock_kdk_road_t;
typedef struct {
    cr_stock_kdk_path_t axis;
    unsigned road_class, lane_count;
    /* Side order: inner-left, inner-right, outer-left, outer-right.
     * Fractions removed at each end, relative to the original side length. */
    float cut_start[CR_STOCK_KDK_SIDE_COUNT], cut_end[CR_STOCK_KDK_SIDE_COUNT];
} cr_stock_kdk_approach_t;
typedef struct {
    unsigned central_class;
    cr_stock_kdk_path_t central_contour;
    size_t road_count;
    cr_stock_kdk_approach_t roads[CR_STOCK_KDK_MAX_ROADS];
} cr_stock_kdk_prepared_t;

/* Stock XYZ Z-up/world units throughout. No default style, GL, logging, native
 * objects or file access. KDX must already be loaded. Planar roads only;
 * Crossing and road_mesh accept planar sampled paths.
 * Camera/route selection stay outside.
 * Failure clears output count; no partially built mesh is usable. */
int cr_stock_kdk_width(const cr_stock_kdk_t *doc, unsigned road_class, unsigned lanes,
                       float *surface, float *with_border);
/* Native planar-length trim behavior on finite, strictly separated samples;
 * interpolates Z but lengths are XY. Finite fractions must each be <1 and
 * their sum <1; negative values extend the corresponding end outwards.
 * Invalid input fails without changing the supplied path. */
int cr_stock_kdk_trim(cr_stock_kdk_path_t *path, float start, float end);
/* Planar sampled paths with local turns <=45 degrees and bounded miters.
 * Positive offset is to the right, matching native ea56cc. No resampling or
 * guessed turn radius; callers supply the axis samples. Output must not alias
 * input (alias rejection preserves it); other failures clear output count.
 * Sharp/returning paths are unsupported. */
int cr_stock_kdk_offset(const cr_stock_kdk_path_t *axis, float offset, cr_stock_kdk_path_t *out);
/* Monotone nonfolding side strips, both oriented in the same path direction.
 * Unequal counts supported; failure clears mesh count. */
int cr_stock_kdk_strip(const cr_stock_kdk_path_t *left, const cr_stock_kdk_path_t *right,
                       uint32_t color, cr_stock_kdk_mesh_t *out);
/* Surface plus separate border bands from sampled axis and original KDX. */
int cr_stock_kdk_road_mesh(const cr_stock_kdk_t *doc, const cr_stock_kdk_path_t *axis,
                           unsigned road_class, unsigned lanes, cr_stock_kdk_mesh_t *out);
/* Prepare 2..20 sampled approaches starting at (0,0,0).
 * Uses offset-path limits above. Supports unambiguous side intersections
 * (including negative start cuts) and opposite approaches. Parallel initial
 * directions can still intersect later. Requires disabled lane-count policy,
 * without lane-direction/continuation hints. For 3 or more roads, gaps above pi fail.
 * Coincident rays and corners at/past the far endpoint fail. No contours/cuts
 * are supplied by the caller.
 * Output road order follows input; failure clears road_count/contour.count. */
int cr_stock_kdk_prepare(const cr_stock_kdk_t *doc, const cr_stock_kdk_road_t *roads, size_t count,
                         cr_stock_kdk_prepared_t *out);
int cr_stock_kdk_build(const cr_stock_kdk_t *doc, const cr_stock_kdk_prepared_t *input,
                       cr_stock_kdk_mesh_t *out);

#ifdef __cplusplus
}
#endif
#endif
