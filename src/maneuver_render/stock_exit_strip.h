#ifndef CR_STOCK_EXIT_STRIP_H
#define CR_STOCK_EXIT_STRIP_H
#include "stock_exit_curve.h"
enum {
    CR_EXIT_CURVE_STRIP_POINTS = (1 << (CR_EXIT_CURVE_BEND_DEPTH + 1)) + 1,
    CR_EXIT_CURVE_STRIP_VERTICES = 2 * CR_EXIT_CURVE_STRIP_POINTS,
    CR_EXIT_CURVE_STRIP_INDICES = 6 * (CR_EXIT_CURVE_STRIP_POINTS - 1)
};
typedef struct {
    unsigned count, index_count;
    cr_stock_kdk_point_t positions[CR_EXIT_CURVE_STRIP_VERTICES];
    float uv[CR_EXIT_CURVE_STRIP_VERTICES][2];
    unsigned short indices[CR_EXIT_CURVE_STRIP_INDICES];
} cr_stock_exit_strip_t;
/* Recovered native band types. Names describe emitted geometry/UV behavior. */
enum {
    CR_EXIT_BAND_LANE = 0,
    CR_EXIT_BAND_GROW_LANE_FIRST = 1,
    CR_EXIT_BAND_SHRINK_LANE_FIRST = 2,
    CR_EXIT_BAND_GROW_GAP_FIRST = 3,
    CR_EXIT_BAND_SHRINK_GAP_FIRST = 4,
    CR_EXIT_BAND_DASH = 7,
    CR_EXIT_BAND_TAPER_GAP = 8
};
/* Type 1..4 and 8 UVs normalize longitudinal distance. Type 8 samples the
 * asphalt edge of the road texture (U=0), rather than a dashed gap texture. */
int cr_stock_exit_strip_band(const cr_stock_exit_curve_t *, unsigned depth, float lower_start,
                             float lower_end, float upper_start, float upper_end,
                             float pattern_length, unsigned band, float lane_width,
                             cr_stock_exit_strip_t *out);
/* Native EAF8C4 control-polygon offset: start/control1 from the start offset,
 * control2/end from the end offset. Positive is right of the oriented axis.
 * Bounded local miters only; returning/degenerate control polygons rejected.
 * This is not an offset of an already sampled curve. Atomic output. */
int cr_stock_exit_curve_offset(const cr_stock_exit_curve_t *, float start, float end,
                               cr_stock_exit_curve_t *out);
/* Native ordinary EA46F8 strip and EA17D4 repeating UV policy. Resolved boundary
 * offsets at each end, positive right; lower <= upper, with positive width at
 * at least one end. Zero width at one end is a supported taper. Native sampling
 * depth 0/3 only. Pattern length in world units. Returns lower-side vertices
 * then upper-side vertices and OEM triangle indices. Folds rejected atomically.
 * No type/admission/texture selection or hatch inference. */
int cr_stock_exit_strip_compile(const cr_stock_exit_curve_t *, unsigned depth, float lower_start,
                                float lower_end, float upper_start, float upper_end,
                                float pattern_length, cr_stock_exit_strip_t *out);
/* The same strip with a longitudinal texture offset in world units: V is
 * (distance + offset) / pattern_length. The native strip pass carries the
 * road length drawn before this strip (13FF674, 136DBEC). As native EA46F8,
 * it keeps folds: the inner edge of a sharp bend may cross itself. */
int cr_stock_exit_strip_offset_compile(const cr_stock_exit_curve_t *, unsigned depth,
                                       float lower_start, float lower_end, float upper_start,
                                       float upper_end, float pattern_length, float offset,
                                       cr_stock_exit_strip_t *out);
/* The offset strip with the explicit V range of a marking style (EA17D4 with
 * +24 set): V runs from v_start to v_end in proportion to the distance
 * along the strip. Requires v_start != v_end. */
int cr_stock_exit_strip_range_compile(const cr_stock_exit_curve_t *, unsigned depth,
                                      float lower_start, float lower_end, float upper_start,
                                      float upper_end, float v_start, float v_end,
                                      cr_stock_exit_strip_t *out);
#endif
