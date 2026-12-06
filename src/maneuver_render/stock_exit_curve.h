#ifndef CR_STOCK_EXIT_CURVE_H
#define CR_STOCK_EXIT_CURVE_H
#include "../common/navigation/road_axis.h"
/* Planar OEM ExitView cubic, in control-point order. No map or lane inference. */
typedef struct {
    cr_stock_kdk_point_t p[4];
} cr_stock_exit_curve_t;
/* Native 137AE5C + EB0438. Positive angle bends to the right. Parent is a
 * row-major rigid planar transform; pivot is (pivot_x, start+length/2).
 * Length is the configured nominal length, not measured curve arc length.
 * Finite angles strictly between -180 and 720 degrees, except the half
 * turns 180 and 540, are supported. Values above 180 preserve the original
 * OEM angle representation; a second leg after a parallel road passes the
 * sum of two such angles unwrapped, whose binary32 sine at 360 is not zero.
 * Output is unchanged on failure. Input/output aliasing is safe. */
int cr_stock_exit_curve_build(float start, float length, float angle, float pivot_x,
                              const float parent[16], cr_stock_exit_curve_t *out);
/* Native EB0438: each control arm keeps its direction and gets a fixed
 * fraction of the endpoint chord. Fails on a zero arm or chord. */
int cr_stock_exit_curve_normalize(cr_stock_exit_curve_t *);
/* Native EAECA4 endpoint frame (t=1); suitable as the next segment's parent. */
int cr_stock_exit_curve_end_frame(const cr_stock_exit_curve_t *, float out[16]);
/* De Casteljau split, t in [0,1]. Outputs must be distinct; either may alias
 * input. Both outputs are unchanged on failure. */
int cr_stock_exit_curve_split(const cr_stock_exit_curve_t *, float t, cr_stock_exit_curve_t *left,
                              cr_stock_exit_curve_t *right);
/* Host bounded tessellation, not an OEM tessellator reconstruction. Control
 * polygon distance to each chord bounds the deviation by tolerance world units.
 * Fails atomically if the existing path capacity cannot meet that bound. */
int cr_stock_exit_curve_sample(const cr_stock_exit_curve_t *, float tolerance,
                               cr_stock_kdk_path_t *out);
/* Resolved successive segments, each starting at its parent's origin. No
 * automatic branch, lane or manoeuvre interpretation. The native endpoint frame
 * is passed to the next constructor; shared endpoints occur once in the path. */
typedef struct {
    float length, angle, pivot_x;
} cr_stock_exit_segment_t;
int cr_stock_exit_curve_chain(const cr_stock_exit_segment_t *, size_t count, const float parent[16],
                              float tolerance, cr_stock_kdk_path_t *out);
/* Internal geometric subdivision metadata assigned by OEM lane wrapper
 * 137B47C..137B50C. These are not runtime configuration choices. */
enum { CR_EXIT_CURVE_STRAIGHT_DEPTH = 0, CR_EXIT_CURVE_BEND_DEPTH = 3 };
/* OEM EB0064 schedule: depth zero emits endpoints, depth three emits the
 * endpoints of sixteen successive dyadic subcurves. Other depths unsupported.
 * This differs from the error-bounded host tessellator above. */
int cr_stock_exit_curve_native_sample(const cr_stock_exit_curve_t *, unsigned depth,
                                      cr_stock_kdk_path_t *out);
/* OEM EAF698 sum of sampled chord lengths; not true arc length. */
int cr_stock_exit_curve_native_length(const cr_stock_exit_curve_t *, unsigned depth, float *out);
typedef struct {
    cr_stock_exit_curve_t shaft, head;
} cr_stock_exit_curve_arrow_t;
/* Terminal single-segment branch of 13730A0. Shaft t is length/nominal_length;
 * the head uses head_length/remainder_sampled_length. If the remainder is too
 * short, extend its endpoint/control2 on the outgoing tangent and renormalize
 * both arms as OEM does. Requires 0 < length < nominal_length.
 * Zero-offset resolved axis only; no lane connectivity or prefix inference.
 * Output is unchanged on failure. */
int cr_stock_exit_curve_arrow_cut(const cr_stock_exit_curve_t *, unsigned depth,
                                  float nominal_length, float length, float head_length,
                                  cr_stock_exit_curve_arrow_t *out);
#endif
