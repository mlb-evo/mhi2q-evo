#include "exit_junction.h"
#include <string.h>

enum { PHONE_HALF_TURN_DEG = 180 };

unsigned cp_exit_direction_of_angle(int degrees) {
    if (degrees <= -PHONE_HALF_TURN_DEG || degrees >= PHONE_HALF_TURN_DEG) {
        return 0;
    }
    unsigned heading = (unsigned)(degrees + CP_EXIT_HEADING_STRAIGHT_DEG);
    return ((heading * CP_EXIT_SECTOR_SCALE + CP_EXIT_SECTOR_HALF_SCALED) /
            CP_EXIT_SECTOR_WIDTH_SCALED) &
           CP_EXIT_SECTOR_MASK;
}

/* Directions of one lane's arrows, highlighted (primary) first, without
 * repeats. A lane without a highlighted angle (outside the half turn, as the
 * unavailable-angle value) keeps its listed arrows. */
static unsigned lane_directions(const cr_lane_record_t *l, unsigned *out) {
    unsigned n = 0, d = cp_exit_direction_of_angle(l->primary);
    if (l->angle_count > CR_LANE_ANGLE_CAPACITY ||
        (!d && l->primary > -PHONE_HALF_TURN_DEG && l->primary < PHONE_HALF_TURN_DEG)) {
        return 0;
    }
    if (d) {
        out[n++] = d;
    }
    for (unsigned j = 0; j < l->angle_count; ++j) {
        unsigned e = cp_exit_direction_of_angle(l->angles[j]), seen = 0;
        if (!e) {
            return 0;
        }
        for (unsigned k = 0; k < n; ++k) {
            seen |= out[k] == e;
        }
        if (!seen) {
            out[n++] = e;
        }
    }
    return n;
}

int cp_exit_junction_from_lanes(const cr_lane_guidance_t *lanes, int route_angle,
                                cp_exit_junction_t *out) {
    const cr_lane_record_t *ordered[CR_LANE_CAPACITY] = {0};
    unsigned route = cp_exit_direction_of_angle(route_angle);
    if (!lanes || !out || !route || !lanes->showing || !lanes->complete || !lanes->count ||
        lanes->count > CR_LANE_CAPACITY) {
        return 0;
    }
    unsigned count = lanes->count, first = UINT16_MAX;
    for (unsigned i = 0; i < count; ++i) {
        if (lanes->lanes[i].position < first) {
            first = lanes->lanes[i].position;
        }
    }
    /* Native order: rightmost lane first. Positions count from the left. */
    for (unsigned i = 0; i < count; ++i) {
        const cr_lane_record_t *l = &lanes->lanes[i];
        unsigned offset = (unsigned)l->position - first;
        if (offset >= count || ordered[count - 1 - offset] ||
            (l->status != CR_LANE_POSSIBLE && l->status != CR_LANE_RECOMMENDED)) {
            return 0;
        }
        ordered[count - 1 - offset] = l;
    }
    memset(out, 0, sizeof(*out));
    out->entrance_lanes = (uint8_t)count;
    out->route = (int8_t)route;
    for (unsigned from = 0; from < count; ++from) {
        const cr_lane_record_t *l = ordered[from];
        unsigned directions[CR_LANE_ANGLE_CAPACITY + 1];
        unsigned n = lane_directions(l, directions);
        if (!n) {
            return 0;
        }
        for (unsigned k = 0; k < n; ++k) {
            unsigned d = directions[k];
            if (out->connection_count == CP_EXIT_RECORDS_CONNECTION_CAPACITY) {
                return 0;
            }
            cp_exit_connection_t c = {CP_EXIT_KIND_ORDINARY,
                                      (uint8_t)(l->status == CR_LANE_RECOMMENDED && d == route),
                                      (uint8_t)from, (uint8_t)d, out->outgoing_lanes[d]};
            out->connections[out->connection_count++] = c;
            ++out->outgoing_lanes[d];
            out->direction_mask |= (uint16_t)(1u << d);
        }
    }
    return 1;
}
