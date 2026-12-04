#include "../src/maneuver_render/map_match.h"
#include <assert.h>
#include <math.h>
#include <string.h>

static cr_map_point_t points[6][4];
static cr_map_edge_t edges[6];
static cr_map_graph_t graph;
static cr_map_guidance_t guidance;
static void reset(void) {
    memset(points, 0, sizeof(points));
    points[0][0] = (cr_map_point_t){0, -100};
    points[0][1] = (cr_map_point_t){0, 0};
    points[1][0] = (cr_map_point_t){0, 0};
    points[1][1] = (cr_map_point_t){100, 0};
    points[2][0] = (cr_map_point_t){0, 0};
    points[2][1] = (cr_map_point_t){0, 100};
    edges[0] = (cr_map_edge_t){10, {0, 1}, 4, points[0], 2};
    edges[1] = (cr_map_edge_t){11, {1, 2}, 4, points[1], 2};
    edges[2] = (cr_map_edge_t){12, {1, 3}, 4, points[2], 2};
    graph = (cr_map_graph_t){edges, 3, {-200, -200, 200, 200}};
    memset(&guidance, 0, sizeof(guidance));
    guidance.now_ms = 10000;
    guidance.fix_ms = guidance.distance_ms = 9500;
    guidance.route_generation = 1;
    guidance.maneuver_generation = 2;
    guidance.active = guidance.has_exit_angle = guidance.has_junction_angles = guidance.fix_valid =
        1;
    guidance.maneuver.icon = ICON_TURN;
    guidance.maneuver.exit_angle = 90;
    guidance.maneuver.junction_angle_count = 1;
    guidance.maneuver.junction_angles[0] = 0;
    guidance.position = (cr_map_point_t){0, -40};
    guidance.course_deg = 0;
    guidance.speed_m_s = 5;
    guidance.distance_m = 40;
}
static void reject(cr_map_match_reason_t expected) {
    cr_map_match_t r = cr_map_match(&graph, &guidance);
    assert(r.reason == expected);
    assert(!r.node_id && !r.incoming_edge_id && !r.outgoing_edge_id);
    assert(!r.route_generation && !r.maneuver_generation && !r.distance_m &&
           !r.incoming_course_deg);
}
static void accept(uint32_t incoming, uint32_t outgoing) {
    cr_map_match_t r = cr_map_match(&graph, &guidance);
    assert(r.reason == CR_MAP_MATCHED && r.node_id == 1);
    assert(r.incoming_edge_id == incoming && r.outgoing_edge_id == outgoing);
    assert(r.route_generation == guidance.route_generation &&
           r.maneuver_generation == guidance.maneuver_generation);
    assert(fabs(r.distance_m - 40) < 1e-6);
}
int main(void) {
    /* Current road is independent of missing phone geometry/distance/junction. */
    reset();
    graph.count = 1;
    edges[0].road_class = 1;
    guidance.has_exit_angle = guidance.has_junction_angles = 0;
    guidance.distance_ms = 0;
    guidance.distance_m = NAN;
    cr_map_road_match_t road = cr_map_match_road(&graph, &guidance);
    assert(road.reason == CR_MAP_MATCHED && road.edge_id == 10 && road.road_class == 1);
    reject(CR_MAP_STALE); /* Junction admission remains strict. */
    guidance.course_deg = 180;
    assert(cr_map_match_road(&graph, &guidance).reason == CR_MAP_MATCHED);
    guidance.course_deg = 90;
    assert(cr_map_match_road(&graph, &guidance).reason == CR_MAP_NO_POSITION);
    guidance.course_deg = 0;
    guidance.fix_ms = guidance.now_ms + 1;
    road = cr_map_match_road(&graph, &guidance);
    assert(road.reason == CR_MAP_STALE && !road.edge_id && !road.road_class);
    guidance.fix_ms = guidance.now_ms - 2001;
    assert(cr_map_match_road(&graph, &guidance).reason == CR_MAP_STALE);
    guidance.fix_ms = 0;
    assert(cr_map_match_road(&graph, &guidance).reason == CR_MAP_STALE);
    guidance.fix_ms = guidance.now_ms;
    guidance.speed_m_s = 0;
    assert(cr_map_match_road(&graph, &guidance).reason == CR_MAP_NO_POSITION);
    guidance.speed_m_s = 5;
    guidance.active = 0;
    assert(cr_map_match_road(&graph, &guidance).reason == CR_MAP_NO_GUIDANCE);
    guidance.active = 1;
    /* Parallel eligible axes must decline even if one is nearer. */
    points[1][0] = (cr_map_point_t){3, -100};
    points[1][1] = (cr_map_point_t){3, 0};
    edges[1] = (cr_map_edge_t){11, {2, 3}, 4, points[1], 2};
    graph.count = 2;
    road = cr_map_match_road(&graph, &guidance);
    assert(road.reason == CR_MAP_AMBIGUOUS_POSITION && !road.edge_id && !road.road_class);
    edges[1].id = edges[0].id;
    assert(cr_map_match_road(&graph, &guidance).reason == CR_MAP_INVALID_GRAPH);
    cr_map_match_t empty = {0};
    assert(empty.reason != CR_MAP_MATCHED);
    reset();
    accept(10, 11);
    /* A rejection after a successful match must not return sticky map IDs. */
    guidance.active = 0;
    reject(CR_MAP_NO_GUIDANCE);
    reset();
    guidance.route_generation = 0;
    reject(CR_MAP_NO_GUIDANCE);
    reset();
    guidance.maneuver_generation = 0;
    reject(CR_MAP_NO_GUIDANCE);
    reset();
    guidance.fix_ms = 7000;
    reject(CR_MAP_STALE);
    reset();
    guidance.distance_ms = 7000;
    reject(CR_MAP_STALE);
    reset();
    guidance.fix_ms = 10001;
    reject(CR_MAP_STALE);
    reset();
    guidance.now_ms = 8000;
    reject(CR_MAP_STALE);
    reset();
    guidance.has_exit_angle = 0;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    reset();
    guidance.has_junction_angles = 0;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    reset();
    guidance.maneuver.exit_angle = NAN;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    reset();
    guidance.maneuver.junction_angles[0] = NAN;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    reset();
    guidance.distance_m = NAN;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    reset();
    guidance.distance_m = -1;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    reset();
    guidance.distance_m = 501;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    for (int icon = ICON_NONE; icon < ICON_COUNT; ++icon) {
        if (icon == ICON_TURN || icon == ICON_APPROACH) {
            continue;
        }
        reset();
        guidance.maneuver.icon = icon;
        reject(CR_MAP_UNSUPPORTED_MANEUVER);
    }
    reset();
    guidance.maneuver.icon = ICON_APPROACH;
    guidance.maneuver.exit_angle = 0;
    guidance.maneuver.junction_angles[0] = 90;
    accept(10, 12);
    reset();
    guidance.fix_valid = 0;
    reject(CR_MAP_NO_POSITION);
    reset();
    guidance.position.x = NAN;
    reject(CR_MAP_NO_POSITION);
    reset();
    guidance.position.x = 30;
    reject(CR_MAP_NO_POSITION);
    reset();
    guidance.course_deg = NAN;
    reject(CR_MAP_NO_POSITION);
    reset();
    guidance.course_deg = 360;
    reject(CR_MAP_NO_POSITION);
    reset();
    guidance.speed_m_s = 0;
    reject(CR_MAP_NO_POSITION);
    reset();
    guidance.speed_m_s = -1;
    reject(CR_MAP_NO_POSITION);
    reset();
    edges[1].road_class = 255;
    reject(CR_MAP_INVALID_GRAPH);
    reset();
    points[1][0].x = 1;
    reject(CR_MAP_INVALID_GRAPH);
    reset();
    points[1][1] = points[1][0];
    reject(CR_MAP_INVALID_GRAPH);
    reset();
    edges[2].id = 11;
    reject(CR_MAP_INVALID_GRAPH);
    reset();
    guidance.distance_m = 80;
    reject(CR_MAP_DISTANCE_MISMATCH);
    cr_map_match_trace_t trace;
    assert(cr_map_match_traced(&graph, &guidance, &trace).reason == CR_MAP_DISTANCE_MISMATCH);
    assert(trace.check == CR_MAP_CHECK_DISTANCE && trace.node_id == 1);
    assert(trace.map_distance_m == 40 && trace.distance_tolerance_m == 8);
    reset();
    guidance.maneuver.exit_angle = -90;
    reject(CR_MAP_TOPOLOGY_MISMATCH);
    assert(cr_map_match_traced(&graph, &guidance, &trace).reason == CR_MAP_TOPOLOGY_MISMATCH);
    assert(trace.check == CR_MAP_CHECK_EXIT_ANGLE && !trace.branches[1].exit_compatible);
    reset();
    guidance.maneuver.junction_angles[0] = 60;
    reject(CR_MAP_TOPOLOGY_MISMATCH);
    assert(cr_map_match_traced(&graph, &guidance, &trace).reason == CR_MAP_TOPOLOGY_MISMATCH);
    assert(trace.check == CR_MAP_CHECK_SIDE_ANGLES && trace.branches[1].exit_compatible);
    reset();
    guidance.has_junction_angles = 0;
    guidance.maneuver.junction_angle_count = 0;
    accept(10, 11);
    guidance.maneuver.exit_angle = 0;
    accept(10, 12);
    guidance.has_exit_angle = 0;
    reject(CR_MAP_UNSUPPORTED_MANEUVER);
    /* The phone requests a valid turn and omits one PSF side branch. */
    reset();
    points[3][0] = (cr_map_point_t){0, 0};
    points[3][1] = (cr_map_point_t){-100, 0};
    edges[3] = (cr_map_edge_t){13, {1, 4}, 3, points[3], 2};
    graph.count = 4;
    cr_map_match_t traced = cr_map_match_traced(&graph, &guidance, &trace);
    assert(traced.reason == CR_MAP_MATCHED && traced.node_id == 1);
    assert(trace.check == CR_MAP_CHECK_NONE && trace.branch_count == 4);
    assert(trace.branches[0].incoming && trace.branches[1].exit_compatible);
    assert(trace.branches[1].edge_id == 11 && trace.branches[1].angle_deg == 90);
    assert(trace.branches[3].edge_id == 13 && trace.branches[3].angle_deg == -90);
    points[4][0] = (cr_map_point_t){0, 0};
    points[4][1] = (cr_map_point_t){-100, 100};
    edges[4] = (cr_map_edge_t){14, {1, 5}, 3, points[4], 2};
    graph.count = 5;
    assert(cr_map_match_traced(&graph, &guidance, &trace).reason == CR_MAP_MATCHED);
    assert(trace.check == CR_MAP_CHECK_NONE && trace.branch_count == 5);
    assert(trace.branches[4].edge_id == 14);
    reset();
    assert(cr_map_match_traced(&graph, &guidance, &trace).reason == CR_MAP_MATCHED);
    assert(trace.check == CR_MAP_CHECK_NONE);
    reset();
    edges[1].road_class = 6;
    reject(CR_MAP_TOPOLOGY_MISMATCH);
    reset();
    graph.bounds[3] = 0;
    reject(CR_MAP_NO_JUNCTION);
    reset();
    guidance.course_deg = 180;
    reject(CR_MAP_NO_JUNCTION);
    /* Two parallel plausible carriageways are not resolved by a best score. */
    reset();
    points[3][0] = (cr_map_point_t){3, -100};
    points[3][1] = (cr_map_point_t){3, 100};
    edges[3] = (cr_map_edge_t){13, {8, 9}, 4, points[3], 2};
    graph.count = 4;
    reject(CR_MAP_AMBIGUOUS_POSITION);
    /* Two near-right exits satisfy the angular tolerance: discard both. */
    reset();
    points[1][1] = (cr_map_point_t){100, 5};
    points[3][0] = (cr_map_point_t){0, 0};
    points[3][1] = (cr_map_point_t){100, -5};
    edges[3] = (cr_map_edge_t){13, {1, 4}, 4, points[3], 2};
    graph.count = 4;
    guidance.maneuver.junction_angle_count = 2;
    guidance.maneuver.junction_angles[0] = 0;
    guidance.maneuver.junction_angles[1] = 90;
    reject(CR_MAP_AMBIGUOUS_MANEUVER);
    /* Unbranched map segmentation does not create a new maneuver. */
    reset();
    points[0][1] = (cr_map_point_t){0, -20};
    edges[0].nodes[1] = 4;
    points[3][0] = (cr_map_point_t){0, -20};
    points[3][1] = (cr_map_point_t){0, 0};
    edges[3] = (cr_map_edge_t){13, {4, 1}, 4, points[3], 2};
    graph.count = 4;
    accept(13, 11);
    /* Pass an earlier crossing and select the indicated turn. */
    points[4][0] = (cr_map_point_t){0, -20};
    points[4][1] = (cr_map_point_t){-50, -20};
    edges[4] = (cr_map_edge_t){14, {4, 5}, 4, points[4], 2};
    graph.count = 5;
    accept(13, 11);
    traced = cr_map_match_traced(&graph, &guidance, &trace);
    assert(traced.reason == CR_MAP_MATCHED && trace.passed_junctions == 1 && trace.node_id == 1);
    /* A fork with two plausible through roads cannot be guessed. */
    points[5][0] = points[4][0];
    points[5][1] = (cr_map_point_t){1, 0};
    edges[5] = (cr_map_edge_t){15, {4, 6}, 4, points[5], 2};
    graph.count = 6;
    reject(CR_MAP_DISTANCE_MISMATCH);
    graph.count = 5;
    /* A nearer candidate inside the distance window has the wrong turn. */
    points[0][1].y = points[3][0].y = points[4][0].y = points[4][1].y = -5;
    accept(13, 11);
    /* Two nodes inside the window can both agree with the phone. */
    points[4][1].x = 50;
    reject(CR_MAP_AMBIGUOUS_MANEUVER);
    /* Model the captured 499 m request with an early crossing at 1.2 m. */
    points[0][1].y = points[3][0].y = points[4][0].y = points[4][1].y = -38.8;
    points[1][0].y = points[1][1].y = points[2][0].y = points[3][1].y = 459;
    points[2][1].y = 530;
    graph.bounds[3] = 600;
    guidance.distance_m = 499;
    traced = cr_map_match_traced(&graph, &guidance, &trace);
    assert(traced.reason == CR_MAP_MATCHED && traced.node_id == 1 && trace.passed_junctions == 1);
    assert(fabs(traced.distance_m - 499) < 1e-6);
    points[1][0].y = points[1][1].y = points[2][0].y = points[3][1].y = 462;
    reject(CR_MAP_DISTANCE_MISMATCH);
    /* Record order is not the direction of travel. */
    reset();
    for (unsigned i = 0; i < 3; ++i) {
        cr_map_point_t p = points[i][0];
        points[i][0] = points[i][1];
        points[i][1] = p;
        uint32_t node = edges[i].nodes[0];
        edges[i].nodes[0] = edges[i].nodes[1];
        edges[i].nodes[1] = node;
    }
    accept(10, 11);
    /* Ground distance follows the actual curved polyline, not the chord. */
    reset();
    points[0][0] = (cr_map_point_t){0, -100};
    points[0][1] = (cr_map_point_t){0, -20};
    points[0][2] = (cr_map_point_t){50, -20};
    points[0][3] = (cr_map_point_t){50, 0};
    edges[0].count = 4;
    points[1][0] = (cr_map_point_t){50, 0};
    points[1][1] = (cr_map_point_t){150, 0};
    points[2][0] = (cr_map_point_t){50, 0};
    points[2][1] = (cr_map_point_t){50, 100};
    guidance.position = (cr_map_point_t){0, -60};
    guidance.distance_m = 110;
    cr_map_match_t curved = cr_map_match(&graph, &guidance);
    assert(curved.reason == CR_MAP_MATCHED && fabs(curved.distance_m - 110) < 1e-6);
    guidance.distance_m = hypot(50, 60);
    reject(CR_MAP_DISTANCE_MISMATCH);
    /* A closed degree-two chain cannot become an inferred maneuver. */
    reset();
    edges[2].nodes[0] = 2;
    edges[2].nodes[1] = 0;
    points[2][0] = (cr_map_point_t){100, 0};
    points[2][1] = (cr_map_point_t){0, -100};
    reject(CR_MAP_NO_JUNCTION);
    /* Reroute/current-maneuver tokens are returned only for the new input. */
    reset();
    accept(10, 11);
    guidance.route_generation = 99;
    guidance.maneuver_generation = 100;
    accept(10, 11);
    guidance.maneuver.exit_angle = -90;
    reject(CR_MAP_TOPOLOGY_MISMATCH);
    return 0;
}
