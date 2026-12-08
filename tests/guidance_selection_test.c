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
static void lane_diagrams(void) {
    cr_lane_guidance_t lanes = {0};
    lanes.count = 3;
    lanes.showing = lanes.complete = 1;
    for (unsigned i = 0; i < lanes.count; ++i) {
        lanes.lanes[i].position = i;
        lanes.lanes[i].status = CR_LANE_POSSIBLE;
        lanes.lanes[i].angle_count = 1;
    }
    /* Shared lane recommending its secondary arrow keeps the straight road. */
    lanes.lanes[2].status = CR_LANE_RECOMMENDED;
    lanes.lanes[2].angle_count = 2;
    lanes.lanes[2].angles[0] = 45;
    cp_guidance_diagram_t shared_diagram;
    assert(cp_guidance_resolve_diagram(45, NULL, 0, &lanes, &shared_diagram));
    assert(shared_diagram.count == 1 && shared_diagram.sides[0] == 0);
    lanes.lanes[0].status = CR_LANE_RECOMMENDED;
    lanes.lanes[2].status = CR_LANE_POSSIBLE;
    /* The photo case is a KDK turn with an explicit straight continuation. */
    lanes.count = 2;
    lanes.lanes[0].angle_count = 1;
    lanes.lanes[0].primary = lanes.lanes[0].angles[0] = -90;
    lanes.lanes[1].angle_count = 1;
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
int main(void) {
    lane_spans();
    lane_diagrams();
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
    {
        /* The recommended arrow stands for the exit angle on its side only. */
        cr_lane_guidance_t panel = {0};
        panel.showing = panel.complete = 1;
        panel.count = 2;
        panel.lanes[0].position = 0;
        panel.lanes[0].status = CR_LANE_POSSIBLE;
        panel.lanes[1].position = 1;
        panel.lanes[1].status = CR_LANE_RECOMMENDED;
        panel.lanes[1].primary = 45;
        assert(cp_guidance_lane_route_angle(&panel, 60) == 45);
        assert(cp_guidance_lane_route_angle(&panel, 30) == 45);
        assert(cp_guidance_lane_route_angle(&panel, -60) == -60);
        assert(cp_guidance_lane_route_angle(&panel, 0) == 0);
        panel.lanes[0].status = CR_LANE_RECOMMENDED;
        assert(cp_guidance_lane_route_angle(&panel, 60) == 60);
        panel.lanes[0].primary = 45;
        assert(cp_guidance_lane_route_angle(&panel, 60) == 45);
        panel.lanes[1].primary = 0;
        panel.lanes[0].primary = 0;
        assert(cp_guidance_lane_route_angle(&panel, 90) == 90);
        assert(cp_guidance_lane_route_angle(&panel, 0) == 0);
        panel.complete = 0;
        assert(cp_guidance_lane_route_angle(&panel, 60) == 60);
    }
    puts("Guidance selection: 256 availability subsets, OEM preference and invalid capability "
         "masks passed");
    return 0;
}
