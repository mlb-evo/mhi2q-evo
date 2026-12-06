#ifndef CR_STOCK_EXIT_AXIS_H
#define CR_STOCK_EXIT_AXIS_H
#include "stock_exit_curve.h"
#include "stock_resources.h"
#include "../common/navigation/exit_topology.h"
enum {
    CR_EXIT_DIRECTION_COUNT = CP_EXIT_DIRECTION_COUNT,
    CR_EXIT_BIFURCATION_COUNT = CP_EXIT_BIFURCATION_COUNT,
    CR_EXIT_AXIS_SEGMENTS = 3
};
typedef struct {
    cr_stock_exit_curve_t curve;
    float nominal_length;
    unsigned depth, source_mark, stage_begin, stage_end;
} cr_stock_exit_axis_segment_t;
typedef struct {
    unsigned count;
    cr_stock_exit_axis_segment_t segments[CR_EXIT_AXIS_SEGMENTS];
} cr_stock_exit_axis_t;
/* Native EB05F4, using the original XML arrays. Angles remain in OEM [0,360)
 * representation; wrapping them before the binary32 constructor changes ties.
 * Bifurcation identifiers are specifically 7 and 9. Atomic outputs. */
int cr_stock_exit_direction_angle(const cr_stock_kdk_t *, unsigned direction, float *out);
int cr_stock_exit_bifurcation_angle(const cr_stock_kdk_t *, unsigned direction, float *out);
/* Resolved geometric roles, not selectable deployment modes or lane inference.
 * These implement the actual stock EVX virtual-getter branch (constant true).
 * All lengths come from the original EVX; parent is a planar rigid frame.
 * Failure preserves output. */
int cr_stock_exit_axis_single(const cr_stock_kdk_t *, float angle, const float parent[16],
                              cr_stock_exit_axis_t *out);
int cr_stock_exit_axis_bifurcation(const cr_stock_kdk_t *, float angle, const float parent[16],
                                   cr_stock_exit_axis_t *out);
int cr_stock_exit_axis_linked_entry(const cr_stock_kdk_t *, float angle, const float parent[16],
                                    cr_stock_exit_axis_t *out);
int cr_stock_exit_axis_linked_exit(const cr_stock_kdk_t *, float angle, const float parent[16],
                                   cr_stock_exit_axis_t *out);
/* 13719B8 parallel-road entrance of a second maneuver (predicate 13692C4):
 * the first leg's route leaves a straight road to one side. One cubic of
 * Bend1LengthParallelRoad + Shoulder2LengthParallelRoad moves the road by
 * ParallelRoadDistance (side < 0: left) without turning it, split after the
 * bend; Ramp2LengthParallelRoad follows straight. */
int cr_stock_exit_axis_parallel_entry(const cr_stock_kdk_t *, int side, const float parent[16],
                                      cr_stock_exit_axis_t *out);
#endif
