#ifndef CP_EXIT_JUNCTION_H
#define CP_EXIT_JUNCTION_H
#include "exit_records.h"
#include "lane_guidance.h"
/* Junction lane data (cp_exit_junction_t) from a CarPlay lane panel, for the
 * stock identifier construction (exit_identifier.h). The stock navigation
 * core fills the same object from map lane connections; here the phone's
 * lanes and arrows stand in for them. Pure data. */

/* Stock direction sectors (navigation core 0x1416F18): 16 sectors of 22.5
 * degrees over a heading in whole degrees where straight ahead is
 * CP_EXIT_HEADING_STRAIGHT_DEG: ((heading * 100 + 1125) / 2250) & 15. */
enum {
    CP_EXIT_HEADING_STRAIGHT_DEG = 180,
    CP_EXIT_SECTOR_SCALE = 100,         /* degrees to hundredths */
    CP_EXIT_SECTOR_WIDTH_SCALED = 2250, /* 22.5 degrees */
    CP_EXIT_SECTOR_HALF_SCALED = 1125,
    CP_EXIT_SECTOR_MASK = 15
};
/* Stock direction of an iAP2 angle (degrees, negative to the left, strictly
 * between -180 and 180); 0 outside that range. */
unsigned cp_exit_direction_of_angle(int degrees);
/* lanes: a complete, showing panel with consecutive positions (any order).
 * route_angle: the maneuver's exit angle. Each lane connects to the direction
 * of every one of its arrows; native lane 0 is the rightmost lane, exit lanes
 * count per direction in native lane order. Adapter policy (not stock data):
 * the phone's recommended lanes are the forced lanes of the route direction.
 * Returns 1, or 0 when the panel cannot be represented. */
int cp_exit_junction_from_lanes(const cr_lane_guidance_t *lanes, int route_angle,
                                cp_exit_junction_t *out);
#endif
