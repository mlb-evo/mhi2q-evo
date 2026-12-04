#include "../src/carplay_manager/navigation/view_selection.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/common/iap2/route_guidance.h"
static void lane_spans(void) {
    /* Independent native A2532C cases: an envelope can contain another exit. */
    const unsigned holes[] = {7, 9, 7}, split[] = {7, 8, 9};
    cp_exit_lane_span_t span;
    assert(cp_guidance_exit_lane_span(holes, 3, 7, &span));
    assert(span.first == 0 && span.last == 2 && span.members == 5);
    assert(cp_guidance_exit_lane_span(split, 3, 8, &span));
    assert(span.first == 1 && span.last == 1 && span.members == 2);
    assert(cp_guidance_exit_lane_span(holes, 3, 8, &span));
    assert(span.first == -1 && span.last == -1 && span.members == 0);
    assert(cp_guidance_exit_lane_span(NULL, 0, 7, &span));
    assert(span.first == -1 && span.last == -1 && span.members == 0);
    cp_exit_lane_span_t saved = span;
    const unsigned invalid[] = {7, 16, 9};
    assert(!cp_guidance_exit_lane_span(invalid, 3, 7, &span));
    assert(!cp_guidance_exit_lane_span(NULL, 1, 7, &span));
    assert(!cp_guidance_exit_lane_span(NULL, 0, 16, &span));
    assert(!memcmp(&saved, &span, sizeof(span)));
}
static void mixed_lanes(void) {
    cr_lane_guidance_t lanes = {0};
    cp_exit_lane_fan_t fan = {0};
    lanes.count = 3;
    lanes.showing = lanes.complete = 1;
    for (unsigned i = 0; i < lanes.count; ++i) {
        lanes.lanes[i].position = i;
        lanes.lanes[i].status = i == 2 ? CR_LANE_RECOMMENDED : CR_LANE_POSSIBLE;
        lanes.lanes[i].primary = i == 2 ? 45 : 0;
        lanes.lanes[i].angle_count = 1;
        lanes.lanes[i].angles[0] = lanes.lanes[i].primary;
    }
    assert(cp_guidance_resolve_fan(IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT, 1, 45, &lanes, &fan));
    assert(fan.count == 3 && fan.recommended == 4 && fan.directions[0] == 8 &&
           fan.directions[2] == 10);
    assert(!cp_guidance_resolve_fan(IAP2_RGD_MT_LEFT_TURN, 1, -90, &lanes, &fan));
    assert(!cp_guidance_resolve_fan(IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT, 1, -45, &lanes, &fan));
    lanes.lanes[2].status = CR_LANE_POSSIBLE;
    lanes.lanes[0].status = CR_LANE_RECOMMENDED;
    assert(cp_guidance_resolve_fan(IAP2_RGD_MT_FOLLOW_ROAD, 0, 0, &lanes, &fan));
    assert(fan.recommended == 1 && fan.directions[2] == 10);
    lanes.lanes[2].angles[1] = 0;
    lanes.lanes[2].angle_count = 2;
    assert(cp_guidance_resolve_fan(IAP2_RGD_MT_FOLLOW_ROAD, 0, 0, &lanes, &fan));
    assert(fan.secondary[2] == 8 && fan.selected == 8);
    /* Shared lane can recommend its secondary direction, without altering raw arrows. */
    lanes.lanes[0].status = CR_LANE_POSSIBLE;
    lanes.lanes[2].status = CR_LANE_RECOMMENDED;
    lanes.lanes[2].primary = 0;
    lanes.lanes[2].angles[0] = 45;
    cr_lane_guidance_t shared = lanes;
    assert(cp_guidance_resolve_fan(IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT, 1, 45, &lanes, &fan));
    assert(fan.directions[2] == 8 && fan.secondary[2] == 10 && fan.selected == 10);
    assert(!memcmp(&shared, &lanes, sizeof(lanes)));
    cp_guidance_diagram_t shared_diagram;
    assert(cp_guidance_resolve_diagram(45, NULL, 0, &lanes, &shared_diagram));
    assert(shared_diagram.count == 1 && shared_diagram.sides[0] == 0);
    lanes.lanes[1] = lanes.lanes[2];
    lanes.lanes[1].position = 1;
    assert(!cp_guidance_resolve_fan(IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT, 1, 45, &lanes, &fan));
    lanes = shared;
    lanes.lanes[2].angles[2] = -45;
    lanes.lanes[2].angle_count = 3;
    assert(!cp_guidance_resolve_fan(IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT, 1, 45, &lanes, &fan));
    lanes = shared;
    lanes.lanes[2].angle_count = 1;
    lanes.lanes[0].status = CR_LANE_RECOMMENDED;
    lanes.lanes[2].status = CR_LANE_POSSIBLE;
    /* The photo case is a KDK turn with an explicit straight continuation. */
    lanes.count = 2;
    lanes.lanes[0].primary = lanes.lanes[0].angles[0] = -90;
    lanes.lanes[1].primary = lanes.lanes[1].angles[0] = 0;
    cp_guidance_diagram_t diagram;
    assert(cp_guidance_resolve_diagram(-90, NULL, 0, &lanes, &diagram));
    assert(diagram.valid && diagram.exit_angle == -90 && diagram.count == 1 &&
           diagram.sides[0] == 0);
    assert(cp_guidance_resolve_diagram(-45, NULL, 0, &lanes, &diagram));
    assert(diagram.exit_angle == -45 && diagram.count == 1 && diagram.sides[0] == 0);
    lanes.count = 1;
    lanes.lanes[0].angle_count = 2;
    lanes.lanes[0].angles[1] = 0;
    assert(cp_guidance_resolve_diagram(-90, NULL, 0, &lanes, &diagram));
    assert(diagram.count == 1 && diagram.sides[0] == 0);
}
static void single_shared_lane(void) {
    const int angles[] = {-45, -23, -22, 22, 23, 45};
    const unsigned directions[] = {6, 7, 7, 9, 9, 10};
    for (unsigned i = 0; i < sizeof(angles) / sizeof(angles[0]); ++i) {
        cr_lane_guidance_t lane = {0};
        cp_exit_lane_fan_t fan = {0};
        lane.count = lane.showing = lane.complete = 1;
        lane.lanes[0].status = CR_LANE_RECOMMENDED;
        lane.lanes[0].angle_count = 2;
        lane.lanes[0].angles[1] = angles[i];
        cr_lane_guidance_t original = lane;
        unsigned type =
            angles[i] < 0 ? IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT : IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT;
        assert(cp_guidance_resolve_fan(type, 1, angles[i], &lane, &fan));
        assert(fan.count == 1 && fan.recommended == 1 && fan.directions[0] == 8 &&
               fan.secondary[0] == directions[i] && fan.selected == directions[i]);
        assert(!memcmp(&lane, &original, sizeof(lane)));
        assert(cp_guidance_resolve_fan(IAP2_RGD_MT_FOLLOW_ROAD, 0, 0, &lane, &fan));
        assert(fan.selected == 8 && fan.secondary[0] == directions[i]);
        assert(!cp_guidance_resolve_fan(type, 0, 0, &lane, &fan)); /* no unique side route */
    }
}
int main(void) {
    lane_spans();
    mixed_lanes();
    single_shared_lane();
    /* Independent literal order mapped from P5092 MVT values 4,5,3,7,2,1,0,6.
     * Values here are our separate scene enum, not the native enum. */
    const unsigned order[] = {5, 8, 4, 6, 3, 2, 1, 7};
    for (unsigned subset = 0; subset < 256; ++subset) {
        unsigned available = subset << 1, expected = 0;
        for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
            if (available & (1u << order[i])) {
                expected = order[i];
                break;
            }
        }
        assert((unsigned)cp_guidance_select_view(available) == expected);
    }
    assert(cp_guidance_select_view(CP_VIEW_AVAILABLE(CP_VIEW_EXIT) |
                                   CP_VIEW_AVAILABLE(CP_VIEW_KDK)) == CP_VIEW_EXIT);
    assert(cp_guidance_select_view(1u) == CP_VIEW_NONE);
    assert(cp_guidance_select_view(1u << 31) == CP_VIEW_NONE);
    cr_lane_guidance_t lanes = {0}, before;
    lanes.count = 3;
    lanes.complete = lanes.showing = 1;
    for (unsigned i = 0; i < 3; ++i) {
        lanes.lanes[i].position = 3 - i;
        lanes.lanes[i].status = i == 0 ? 2 : 1;
    }
    before = lanes;
    assert(cp_guidance_straight_lanes(IAP2_RGD_MT_FOLLOW_ROAD, &lanes) == 4);
    assert(lanes.lanes[0].position == 1 && lanes.lanes[2].status == 2);
    assert(!cp_guidance_straight_lanes(IAP2_RGD_MT_STRAIGHT_AHEAD, &lanes));
    assert(!cp_guidance_straight_lanes(IAP2_RGD_MT_LEFT_TURN, &lanes));
    lanes = before;
    lanes.lanes[1].angles[0] = -90;
    lanes.lanes[1].angle_count = 1;
    before = lanes;
    assert(!cp_guidance_straight_lanes(IAP2_RGD_MT_NO_TURN, &lanes));
    assert(!memcmp(&before, &lanes, sizeof(lanes)));
    lanes.lanes[1].angle_count = 0;
    lanes.lanes[1].position = 3;
    assert(!cp_guidance_straight_lanes(IAP2_RGD_MT_FOLLOW_ROAD, &lanes));
    lanes.lanes[1].position = 2;
    lanes.complete = 0;
    assert(!cp_guidance_straight_lanes(IAP2_RGD_MT_FOLLOW_ROAD, &lanes));
    puts("Guidance selection: 256 availability subsets, OEM preference and invalid capability "
         "masks passed");
    return 0;
}
