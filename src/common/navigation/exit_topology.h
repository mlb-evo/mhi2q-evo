#ifndef CP_EXIT_TOPOLOGY_H
#define CP_EXIT_TOPOLOGY_H
#include "lane_guidance.h"
/* Native ExitView direction space, shared by semantic owner and geometry.
 * These are model identifiers, not CarPlay angle values or BAP wire enums. */
enum {
    CP_EXIT_DIRECTION_COUNT = 16,
    CP_EXIT_BRANCH_CAPACITY = 3,
    CP_EXIT_SIDE_DIRECTION_FIRST = 6,
    CP_EXIT_SIDE_DIRECTION_LAST = 10,
    CP_EXIT_BIFURCATION_COUNT = 2,
    CP_EXIT_DIRECTION_BIFURCATION_LEFT = 7,
    CP_EXIT_DIRECTION_STRAIGHT = 8,
    CP_EXIT_DIRECTION_BIFURCATION_RIGHT = 9
};
typedef struct {
    int first, last;
    unsigned members;
} cp_exit_lane_span_t;
/* first/last are the native inclusive envelope. members retains holes: the
 * envelope alone does not establish that every enclosed lane uses this exit. */
/* Resolved one-to-one group: the same ordered lanes survive both endpoints.
 * Origins are native lane-position units, not meters or CarPlay lane IDs.
 * This cannot represent a merge, split, opening/closing lane, or holes in branch membership. The
 * recommendation mask may still be sparse. The semantic owner must establish affiliation before
 * supplying this geometry. */
typedef struct {
    unsigned count, recommended;
    float entrance_origin, outgoing_origin;
} cp_exit_lane_group_t;
/* Ordered physical lanes. A boundary lane may also feed one second branch;
 * that branch shares the same entrance/outgoing lane position. No lane opening,
 * closing or inferred lateral transition. IDs are native model directions. */
typedef struct {
    unsigned count, recommended, directions[CR_LANE_CAPACITY];
    float entrance_origin, outgoing_origin;
    unsigned secondary[CR_LANE_CAPACITY], selected;
} cp_exit_lane_fan_t;
/* Explicit prepared-row evidence for one opening/closing outer lane. These
 * width rules are geometry data, not a selectable runtime configuration. */
enum { CP_EXIT_WIDTH_PRESENT, CP_EXIT_WIDTH_LANE_THEN_GAP, CP_EXIT_WIDTH_GAP_THEN_LANE };
typedef struct {
    unsigned count, recommended, direction;
    float entrance[CR_LANE_CAPACITY], outgoing[CR_LANE_CAPACITY];
    unsigned entrance_width[CR_LANE_CAPACITY], outgoing_width[CR_LANE_CAPACITY];
} cp_exit_lane_layout_t;
/* Topological validation shared by the semantic owner and geometry consumer.
 * Ordered branch intervals may touch at a shared lane, never cross. */
static inline unsigned cp_exit_fan_branches(const cp_exit_lane_fan_t *fan) {
    unsigned mask = 0, previous = 0;
    if (!fan || !fan->count || fan->count > CR_LANE_CAPACITY) {
        return 0;
    }
    for (unsigned i = 0; i < CR_LANE_CAPACITY; ++i) {
        unsigned d = fan->directions[i], e = fan->secondary[i];
        if (i >= fan->count) {
            if (d || e) {
                return 0;
            }
            continue;
        }
        if (!d || d >= CP_EXIT_DIRECTION_COUNT || e >= CP_EXIT_DIRECTION_COUNT || e == d) {
            return 0;
        }
        unsigned low = e && e < d ? e : d, high = e > d ? e : d;
        if ((i && low < previous) ||
            (e && d != CP_EXIT_DIRECTION_STRAIGHT && e != CP_EXIT_DIRECTION_STRAIGHT)) {
            return 0;
        }
        previous = high;
        mask |= 1u << d;
        if (e) {
            mask |= 1u << e;
        }
    }
    unsigned branches = 0, left = 0, right = 0;
    for (unsigned d = 1; d < CP_EXIT_DIRECTION_COUNT; ++d) {
        if (!(mask & (1u << d))) {
            continue;
        }
        ++branches;
        left += d < CP_EXIT_DIRECTION_STRAIGHT;
        right += d > CP_EXIT_DIRECTION_STRAIGHT;
    }
    if (branches > 1 && (!(mask & (1u << CP_EXIT_DIRECTION_STRAIGHT)) || left > 1 || right > 1 ||
                         (mask & ~(((1u << (CP_EXIT_SIDE_DIRECTION_LAST + 1)) - 1) ^
                                   ((1u << CP_EXIT_SIDE_DIRECTION_FIRST) - 1))))) {
        return 0;
    }
    return mask;
}
#endif
