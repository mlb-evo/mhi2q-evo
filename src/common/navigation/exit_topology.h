#ifndef CP_EXIT_TOPOLOGY_H
#define CP_EXIT_TOPOLOGY_H
#include "lane_guidance.h"
/* Native ExitView direction space, shared by semantic owner and geometry.
 * These are model identifiers, not CarPlay angle values or BAP wire enums. */
enum {
    CP_EXIT_DIRECTION_COUNT = 16,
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
#endif
