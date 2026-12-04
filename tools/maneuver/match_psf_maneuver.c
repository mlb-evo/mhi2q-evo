/* Host adapter for the production-independent C matching kernel. Numeric stdin
 * and JSON stdout are data, not diagnostic logging. No head-unit I/O. */
#include "../../src/maneuver_render/map_match.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

enum { MAX_REPLAY_EDGES = 4096, MAX_REPLAY_POINTS = 1000000 };
static const char *reason_name(cr_map_match_reason_t reason) {
    switch (reason) {
    case CR_MAP_MATCHED:
        return "matched";
    case CR_MAP_NO_GUIDANCE:
        return "no_carplay_guidance";
    case CR_MAP_STALE:
        return "stale_input";
    case CR_MAP_UNSUPPORTED_MANEUVER:
        return "insufficient_carplay_geometry";
    case CR_MAP_INVALID_GRAPH:
        return "invalid_map";
    case CR_MAP_NO_POSITION:
        return "no_position_match";
    case CR_MAP_AMBIGUOUS_POSITION:
        return "ambiguous_position";
    case CR_MAP_NO_JUNCTION:
        return "no_complete_junction";
    case CR_MAP_DISTANCE_MISMATCH:
        return "carplay_distance_mismatch";
    case CR_MAP_TOPOLOGY_MISMATCH:
        return "carplay_topology_mismatch";
    case CR_MAP_AMBIGUOUS_MANEUVER:
        return "ambiguous_maneuver";
    }
    return "unknown";
}
int main(void) {
    cr_map_guidance_t s = {0};
    cr_map_graph_t graph = {0};
    if (scanf("%" SCNu64 "%" SCNu64 "%" SCNu64 "%" SCNu64 "%" SCNu64, &s.now_ms, &s.fix_ms,
              &s.distance_ms, &s.route_generation, &s.maneuver_generation) != 5 ||
        scanf("%d%d%d%d%d%lf%lf%lf%lf%lf%f%d", &s.active, &s.maneuver.icon, &s.has_exit_angle,
              &s.has_junction_angles, &s.fix_valid, &s.position.x, &s.position.y, &s.course_deg,
              &s.speed_m_s, &s.distance_m, &s.maneuver.exit_angle,
              &s.maneuver.junction_angle_count) != 12 ||
        s.maneuver.junction_angle_count < 0 ||
        s.maneuver.junction_angle_count > MAX_JUNCTION_ANGLES) {
        return 2;
    }
    for (int i = 0; i < s.maneuver.junction_angle_count; ++i) {
        if (scanf("%f", s.maneuver.junction_angles + i) != 1) {
            return 2;
        }
    }
    if (scanf("%lf%lf%lf%lf%zu", graph.bounds, graph.bounds + 1, graph.bounds + 2, graph.bounds + 3,
              &graph.count) != 5 ||
        graph.count > MAX_REPLAY_EDGES) {
        return 2;
    }
    cr_map_edge_t *edges = calloc(graph.count ? graph.count : 1, sizeof(*edges));
    if (!edges) {
        return 2;
    }
    graph.edges = edges;
    size_t total = 0;
    int status = 2;
    for (size_t i = 0; i < graph.count; ++i) {
        cr_map_edge_t *e = edges + i;
        if (scanf("%" SCNu32 "%" SCNu32 "%" SCNu32 "%u%zu", &e->id, e->nodes, e->nodes + 1,
                  &e->road_class, &e->count) != 5 ||
            e->count > MAX_REPLAY_POINTS - total) {
            goto cleanup;
        }
        total += e->count;
        cr_map_point_t *points = calloc(e->count ? e->count : 1, sizeof(*points));
        if (!points) {
            goto cleanup;
        }
        e->points = points;
        for (size_t j = 0; j < e->count; ++j) {
            if (scanf("%lf%lf", &points[j].x, &points[j].y) != 2) {
                goto cleanup;
            }
        }
    }
    cr_map_match_t result = cr_map_match(&graph, &s);
    printf("{\"use_map\":%s,\"reason\":\"%s\",\"route_generation\":%" PRIu64
           ",\"maneuver_generation\":%" PRIu64 ",\"node_id\":%" PRIu32
           ",\"incoming_edge_id\":%" PRIu32 ",\"outgoing_edge_id\":%" PRIu32
           ",\"distance_m\":%.9g,\"incoming_course_deg\":%.9g}\n",
           result.reason == CR_MAP_MATCHED ? "true" : "false", reason_name(result.reason),
           result.route_generation, result.maneuver_generation, result.node_id,
           result.incoming_edge_id, result.outgoing_edge_id, result.distance_m,
           result.incoming_course_deg);
    status = 0;
cleanup:
    for (size_t i = 0; i < graph.count; ++i) {
        free((void *)edges[i].points);
    }
    free(edges);
    return status;
}
