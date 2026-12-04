#ifndef CP_GUIDANCE_DIAGRAM_H
#define CP_GUIDANCE_DIAGRAM_H
#include "maneuver_state.h"
/* Manager-resolved phone schematic, in signed degrees. Separate from verified
 * map axes: lane arrows can establish an unselected straight continuation. */
typedef struct {
    unsigned valid, count;
    int exit_angle, sides[MAX_JUNCTION_ANGLES];
} cp_guidance_diagram_t;
#endif
