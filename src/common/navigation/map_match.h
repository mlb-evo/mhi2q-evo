#ifndef CR_MAP_MATCH_H
#define CR_MAP_MATCH_H
#include <stddef.h>
#include <stdint.h>
#include "maneuver_state.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    CR_MAP_MAX_LOOKAHEAD_M = 500,
    CR_MAP_MAX_EDGES = 1024,
    CR_MAP_POSITION_TOLERANCE_M = 8,
    CR_MAP_COURSE_TOLERANCE_DEG = 15,
    CR_MAP_CONTINUATION_TOLERANCE_DEG = 12
}; /* Local graph bounds. */

/* Local ground-metre coordinates, +X east, +Y north. No map routing is done.
 * The caller supplies a complete graph inside bounds; boundary nodes cannot
 * establish junction degree. CarPlay remains the sole maneuver authority. */
typedef struct {
    double x, y;
} cr_map_point_t;
typedef struct {
    uint32_t id, nodes[2];
    unsigned road_class;
    const cr_map_point_t *points;
    size_t count;
} cr_map_edge_t;
typedef struct {
    const cr_map_edge_t *edges;
    size_t count;
    double bounds[4]; /* xmin,ymin,xmax,ymax; strict interior only */
} cr_map_graph_t;
/* Presence means original explicit phone fields, never an angle inferred by
 * an icon/BAP fallback. Distance is already normalized to metres. fix_valid
 * requires a valid position/course sample, not merely a checksum-valid NMEA
 * sentence. Invalidate it on source retirement; all times share one clock. */
typedef struct {
    uint64_t now_ms, fix_ms, distance_ms, route_generation, maneuver_generation;
    int active, has_exit_angle, has_junction_angles, fix_valid;
    maneuver_state_t maneuver;
    cr_map_point_t position;
    double course_deg, speed_m_s, distance_m;
} cr_map_guidance_t;
typedef enum {
    CR_MAP_NO_GUIDANCE,
    CR_MAP_STALE,
    CR_MAP_UNSUPPORTED_MANEUVER,
    CR_MAP_INVALID_GRAPH,
    CR_MAP_NO_POSITION,
    CR_MAP_AMBIGUOUS_POSITION,
    CR_MAP_NO_JUNCTION,
    CR_MAP_DISTANCE_MISMATCH,
    CR_MAP_TOPOLOGY_MISMATCH,
    CR_MAP_AMBIGUOUS_MANEUVER,
    CR_MAP_MATCHED
} cr_map_match_reason_t;
typedef struct {
    cr_map_match_reason_t reason;
    uint64_t route_generation, maneuver_generation;
    uint32_t node_id, incoming_edge_id, outgoing_edge_id;
    double distance_m, incoming_course_deg;
} cr_map_match_t;

/* Bounded diagnostic snapshot. Branch angles are relative to the incoming
 * road heading. One extra slot records the branch that exceeds the limit. */
enum { CR_MAP_MAX_APPROACHES = 20, CR_MAP_TRACE_BRANCHES = CR_MAP_MAX_APPROACHES + 1 };
typedef enum {
    CR_MAP_CHECK_NONE,
    CR_MAP_CHECK_LOOKAHEAD,
    CR_MAP_CHECK_DISTANCE,
    CR_MAP_CHECK_BRANCH_LIMIT,
    CR_MAP_CHECK_BRANCH_COUNT,
    CR_MAP_CHECK_EXIT_ANGLE,
    CR_MAP_CHECK_SIDE_ANGLES,
    CR_MAP_CHECK_COUNT
} cr_map_check_t;
typedef struct {
    uint32_t edge_id;
    unsigned road_class, incoming, exit_compatible;
    double angle_deg;
} cr_map_branch_trace_t;
typedef struct {
    cr_map_check_t check;
    uint32_t node_id;
    double map_distance_m, distance_tolerance_m;
    unsigned branch_count, passed_junctions;
    cr_map_branch_trace_t branches[CR_MAP_TRACE_BRANCHES];
} cr_map_match_trace_t;
/* Current-road evidence does not depend on a junction, phone angles or distance.
 * A unique nearby axis and compatible course are mandatory. */
typedef struct {
    cr_map_match_reason_t reason;
    uint32_t edge_id;
    unsigned road_class;
} cr_map_road_match_t;
cr_map_road_match_t cr_map_match_road(const cr_map_graph_t *, const cr_map_guidance_t *);
/* Stateless: every decline clears IDs and generations. Never retain a previous
 * map result across mismatch, stale data, reroute, maneuver change or disconnect.
 * Only CR_MAP_MATCHED permits map use; every other reason means CarPlay geometry.
 * A match is a geometric hypothesis, not proof of map access/one-way legality. */
cr_map_match_t cr_map_match(const cr_map_graph_t *, const cr_map_guidance_t *);
cr_map_match_t cr_map_match_traced(const cr_map_graph_t *, const cr_map_guidance_t *,
                                   cr_map_match_trace_t *);
#ifdef __cplusplus
}
#endif
#endif
