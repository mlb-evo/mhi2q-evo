#include "view_selection.h"
#include "../../common/iap2/route_guidance.h"
#include <string.h>
cp_guidance_view_t cp_guidance_select_view(unsigned available) {
    /* P5092 RenderingControl constructor preference, with independent wire IDs.
     * A missing producer capability stays unavailable instead of borrowing data
     * from a different maneuver or an unrelated rendering component. */
    static const cp_guidance_view_t priority[] = {
        CP_VIEW_DESTINATION, CP_VIEW_OFFROAD, CP_VIEW_UTURN,  CP_VIEW_PREPARE,
        CP_VIEW_EXIT,        CP_VIEW_KDK,     CP_VIEW_FOLLOW, CP_VIEW_EXCEPTION};
    if (available & ~CP_VIEW_AVAILABLE_ALL) {
        return CP_VIEW_NONE;
    }
    for (size_t i = 0; i < sizeof(priority) / sizeof(priority[0]); ++i) {
        if (available & CP_VIEW_AVAILABLE(priority[i])) {
            return priority[i];
        }
    }
    return CP_VIEW_NONE;
}

unsigned cp_guidance_straight_lanes(unsigned type, cr_lane_guidance_t *lanes) {
    cr_lane_guidance_t sorted;
    unsigned mask = 0;
    if (!lanes || (type != IAP2_RGD_MT_FOLLOW_ROAD && type != IAP2_RGD_MT_NO_TURN) ||
        !lanes->showing || !lanes->complete || !lanes->count || lanes->count > CR_LANE_CAPACITY) {
        return 0;
    }
    sorted = *lanes;
    for (unsigned i = 0; i < sorted.count; ++i) {
        cr_lane_record_t *l = &sorted.lanes[i];
        if (l->position == UINT16_MAX || l->primary != 0 ||
            l->angle_count > CR_LANE_ANGLE_CAPACITY ||
            (l->status != CR_LANE_POSSIBLE && l->status != CR_LANE_RECOMMENDED)) {
            return 0;
        }
        for (unsigned j = 0; j < l->angle_count; ++j) {
            if (l->angles[j] != 0) {
                return 0;
            }
        }
        for (unsigned j = i; j && sorted.lanes[j - 1].position > sorted.lanes[j].position; --j) {
            cr_lane_record_t t = sorted.lanes[j - 1];
            sorted.lanes[j - 1] = sorted.lanes[j];
            sorted.lanes[j] = t;
        }
    }
    for (unsigned i = 0; i < sorted.count; ++i) {
        if (i && sorted.lanes[i].position != sorted.lanes[i - 1].position + 1u) {
            return 0;
        }
        if (sorted.lanes[i].status == CR_LANE_RECOMMENDED) {
            mask |= 1u << i;
        }
    }
    if (mask) {
        *lanes = sorted;
    }
    return mask;
}

int cp_guidance_exit_lane_span(const unsigned *directions, size_t count, unsigned direction,
                               cp_exit_lane_span_t *out) {
    cp_exit_lane_span_t span = {-1, -1, 0};
    if (!out || count > CR_LANE_CAPACITY || (count && !directions) ||
        direction >= CP_EXIT_DIRECTION_COUNT) {
        return 0;
    }
    for (size_t i = 0; i < count; ++i) {
        if (directions[i] >= CP_EXIT_DIRECTION_COUNT) {
            return 0;
        }
        if (directions[i] != direction) {
            continue;
        }
        if (span.first < 0) {
            span.first = (int)i;
        }
        span.last = (int)i;
        span.members |= 1u << i;
    }
    *out = span;
    return 1;
}

/* The stock profile's side bins are +/-22.5 and +/-45 degrees. Integer phone
 * angles 22/23 share the half-degree bin; larger turns remain KDK. */
enum {
    SIDE_SHALLOW_LOW_DEG = 22,
    SIDE_SHALLOW_HIGH_DEG = 23,
    SIDE_WIDE_DEG = 45,
    PHONE_HALF_TURN_DEG = 180,
    DIAGRAM_DIRECTION_TOLERANCE_DEG = 1
};
static unsigned lane_direction(int angle) {
    switch (angle) {
    case 0:
        return CP_EXIT_DIRECTION_STRAIGHT;
    case -SIDE_WIDE_DEG:
        return CP_EXIT_SIDE_DIRECTION_FIRST;
    case SIDE_WIDE_DEG:
        return CP_EXIT_SIDE_DIRECTION_LAST;
    case -SIDE_SHALLOW_LOW_DEG:
    case -SIDE_SHALLOW_HIGH_DEG:
        return CP_EXIT_DIRECTION_BIFURCATION_LEFT;
    case SIDE_SHALLOW_LOW_DEG:
    case SIDE_SHALLOW_HIGH_DEG:
        return CP_EXIT_DIRECTION_BIFURCATION_RIGHT;
    default:
        return 0;
    }
}
static int lane_snapshot(const cr_lane_guidance_t *lanes) {
    if (!lanes || !lanes->showing || !lanes->complete || !lanes->count ||
        lanes->count > CR_LANE_CAPACITY) {
        return 0;
    }
    for (unsigned i = 0; i < lanes->count; ++i) {
        const cr_lane_record_t *l = &lanes->lanes[i];
        if (l->position == UINT16_MAX || l->angle_count > CR_LANE_ANGLE_CAPACITY ||
            (l->status != CR_LANE_POSSIBLE && l->status != CR_LANE_RECOMMENDED) ||
            l->primary <= -PHONE_HALF_TURN_DEG || l->primary >= PHONE_HALF_TURN_DEG) {
            return 0;
        }
        for (unsigned j = 0; j < l->angle_count; ++j) {
            if (l->angles[j] <= -PHONE_HALF_TURN_DEG || l->angles[j] >= PHONE_HALF_TURN_DEG) {
                return 0;
            }
        }
        for (unsigned j = 0; j < i; ++j) {
            if (lanes->lanes[j].position == l->position) {
                return 0;
            }
        }
    }
    return 1;
}
int cp_guidance_selected_angle(unsigned type, unsigned has_exit, int exit_angle,
                               const cr_lane_guidance_t *lanes, int *out) {
    if (!out) {
        return 0;
    }
    if (has_exit) {
        if (exit_angle <= -PHONE_HALF_TURN_DEG || exit_angle >= PHONE_HALF_TURN_DEG) {
            return 0;
        }
        *out = exit_angle;
        return 1;
    }
    if (type == IAP2_RGD_MT_FOLLOW_ROAD || type == IAP2_RGD_MT_NO_TURN ||
        type == IAP2_RGD_MT_STRAIGHT_AHEAD) {
        *out = 0;
        return 1;
    }
    int side;
    switch (type) {
    case IAP2_RGD_MT_LEFT_TURN:
    case IAP2_RGD_MT_LEFT_TURN_AT_END:
    case IAP2_RGD_MT_SHARP_LEFT_TURN:
    case IAP2_RGD_MT_SLIGHT_LEFT_TURN:
    case IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT:
    case IAP2_RGD_MT_KEEP_LEFT:
    case IAP2_RGD_MT_CHANGE_HIGHWAY_LEFT:
        side = -1;
        break;
    case IAP2_RGD_MT_RIGHT_TURN:
    case IAP2_RGD_MT_RIGHT_TURN_AT_END:
    case IAP2_RGD_MT_SHARP_RIGHT_TURN:
    case IAP2_RGD_MT_SLIGHT_RIGHT_TURN:
    case IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT:
    case IAP2_RGD_MT_KEEP_RIGHT:
    case IAP2_RGD_MT_CHANGE_HIGHWAY_RIGHT:
        side = 1;
        break;
    case IAP2_RGD_MT_OFF_RAMP:
    case IAP2_RGD_MT_ON_RAMP:
    case IAP2_RGD_MT_CHANGE_HIGHWAY:
        side = 0;
        break;
    default:
        return 0;
    }
    if (!lane_snapshot(lanes)) {
        return 0;
    }
    int selected = 0, found = 0;
    for (unsigned i = 0; i < lanes->count; ++i) {
        const cr_lane_record_t *l = &lanes->lanes[i];
        if (l->status != CR_LANE_RECOMMENDED) {
            continue;
        }
        if (found && selected != l->primary) {
            return 0;
        }
        selected = l->primary;
        found = 1;
    }
    if (!found || (side < 0 && selected >= 0) || (side > 0 && selected <= 0)) {
        return 0;
    }
    *out = selected;
    return 1;
}
int cp_guidance_resolve_fan(unsigned type, unsigned has_exit, int exit_angle,
                            cr_lane_guidance_t *lanes, cp_exit_lane_fan_t *out) {
    int side = 0, follow = 0;
    switch (type) {
    case IAP2_RGD_MT_FOLLOW_ROAD:
    case IAP2_RGD_MT_NO_TURN:
    case IAP2_RGD_MT_STRAIGHT_AHEAD:
        follow = 1;
        break;
    case IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT:
    case IAP2_RGD_MT_KEEP_LEFT:
    case IAP2_RGD_MT_CHANGE_HIGHWAY_LEFT:
        side = -1;
        break;
    case IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT:
    case IAP2_RGD_MT_KEEP_RIGHT:
    case IAP2_RGD_MT_CHANGE_HIGHWAY_RIGHT:
        side = 1;
        break;
    case IAP2_RGD_MT_OFF_RAMP:
    case IAP2_RGD_MT_ON_RAMP:
    case IAP2_RGD_MT_CHANGE_HIGHWAY:
        break;
    default:
        return 0;
    }
    if (!out || !lane_snapshot(lanes)) {
        return 0;
    }
    cr_lane_guidance_t sorted = *lanes;
    cp_exit_lane_fan_t fan = {0};
    int selected_angle;
    if (!cp_guidance_selected_angle(type, has_exit, exit_angle, lanes, &selected_angle)) {
        return 0;
    }
    unsigned selected = lane_direction(selected_angle);
    if (!selected) {
        return 0;
    }
    for (unsigned i = 0; i < sorted.count; ++i) {
        for (unsigned j = i; j && sorted.lanes[j - 1].position > sorted.lanes[j].position; --j) {
            cr_lane_record_t temp = sorted.lanes[j - 1];
            sorted.lanes[j - 1] = sorted.lanes[j];
            sorted.lanes[j] = temp;
        }
    }
    fan.count = sorted.count;
    fan.selected = selected;
    for (unsigned i = 0; i < sorted.count; ++i) {
        const cr_lane_record_t *l = &sorted.lanes[i];
        unsigned direction = lane_direction(l->primary);
        if (!direction || (i && l->position != sorted.lanes[i - 1].position + 1u)) {
            return 0;
        }
        fan.directions[i] = direction;
        for (unsigned j = 0; j < l->angle_count; ++j) {
            unsigned other = lane_direction(l->angles[j]);
            if (!other) {
                return 0;
            }
            if (other != direction) {
                if (fan.secondary[i] && fan.secondary[i] != other) {
                    return 0;
                }
                fan.secondary[i] = other;
            }
        }
        if (l->status == CR_LANE_RECOMMENDED) {
            if (direction != selected && fan.secondary[i] != selected) {
                return 0;
            }
            fan.recommended |= 1u << i;
        }
    }
    unsigned branches = cp_exit_fan_branches(&fan);
    if (!fan.recommended || !branches ||
        (type == IAP2_RGD_MT_STRAIGHT_AHEAD && branches == (1u << CP_EXIT_DIRECTION_STRAIGHT)) ||
        (follow && selected != CP_EXIT_DIRECTION_STRAIGHT) ||
        (side < 0 && selected >= CP_EXIT_DIRECTION_STRAIGHT) ||
        (side > 0 && selected <= CP_EXIT_DIRECTION_STRAIGHT)) {
        return 0;
    }
    *lanes = sorted;
    *out = fan;
    return 1;
}
static int diagram_add(cp_guidance_diagram_t *d, int angle) {
    if (angle == -PHONE_HALF_TURN_DEG || angle == PHONE_HALF_TURN_DEG) {
        return 1;
    }
    if (angle < -PHONE_HALF_TURN_DEG || angle > PHONE_HALF_TURN_DEG) {
        return 0;
    }
    int delta = angle - d->exit_angle;
    if (delta >= -DIAGRAM_DIRECTION_TOLERANCE_DEG && delta <= DIAGRAM_DIRECTION_TOLERANCE_DEG) {
        return 1;
    }
    for (unsigned i = 0; i < d->count; ++i) {
        delta = angle - d->sides[i];
        if (delta >= -DIAGRAM_DIRECTION_TOLERANCE_DEG && delta <= DIAGRAM_DIRECTION_TOLERANCE_DEG) {
            return 1;
        }
    }
    if (d->count == MAX_JUNCTION_ANGLES) {
        return 0;
    }
    unsigned i = d->count++;
    while (i && d->sides[i - 1] > angle) {
        d->sides[i] = d->sides[i - 1];
        --i;
    }
    d->sides[i] = angle;
    return 1;
}
int cp_guidance_resolve_diagram(int exit_angle, const int *sides, unsigned count,
                                const cr_lane_guidance_t *lanes, cp_guidance_diagram_t *out) {
    cp_guidance_diagram_t d = {0};
    if (!out || count > MAX_JUNCTION_ANGLES || (count && !sides) ||
        exit_angle <= -PHONE_HALF_TURN_DEG || exit_angle >= PHONE_HALF_TURN_DEG) {
        return 0;
    }
    d.valid = 1;
    d.exit_angle = exit_angle;
    for (unsigned i = 0; i < count; ++i) {
        if (!diagram_add(&d, sides[i])) {
            return 0;
        }
    }
    if (lane_snapshot(lanes)) {
        for (unsigned i = 0; i < lanes->count; ++i) {
            const cr_lane_record_t *l = &lanes->lanes[i];
            int exact = 0;
            for (unsigned j = 0; j < l->angle_count; ++j) {
                exact |= l->angles[j] == exit_angle;
            }
            if (l->status == CR_LANE_RECOMMENDED && !exact &&
                ((l->primary < 0) != (exit_angle < 0) || (l->primary > 0) != (exit_angle > 0))) {
                *out = d; /* lane event disagrees with the selected maneuver */
                return 1;
            }
        }
        for (unsigned i = 0; i < lanes->count; ++i) {
            const cr_lane_record_t *l = &lanes->lanes[i];
            int selected = l->status == CR_LANE_RECOMMENDED, exact = 0;
            for (unsigned j = 0; j < l->angle_count; ++j) {
                exact |= l->angles[j] == exit_angle;
            }
            /* A simplified highlighted turn arrow is the selected route, not
             * a second road when its angle differs from the maneuver angle. */
            if ((!selected || exact) && !diagram_add(&d, l->primary)) {
                return 0;
            }
            for (unsigned j = 0; j < l->angle_count; ++j) {
                if (selected && !exact && l->angles[j] == l->primary) {
                    continue;
                }
                if (!diagram_add(&d, l->angles[j])) {
                    return 0;
                }
            }
        }
    }
    *out = d;
    return 1;
}
