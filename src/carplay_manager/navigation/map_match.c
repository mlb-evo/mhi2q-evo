#include "../../common/navigation/map_match.h"
#include "../../common/carplay_nav.h"
#include "../../common/navigation/road_axis.h"
#include <math.h>
#include <string.h>

/* Conservative local matching policy, not protocol values or runtime options. */
static const double pi = 3.14159265358979323846;
static const double position_tolerance_m = CR_MAP_POSITION_TOLERANCE_M,
                    course_tolerance_deg = CR_MAP_COURSE_TOLERANCE_DEG;
static const double angle_tolerance_deg = CR_MAP_CONTINUATION_TOLERANCE_DEG,
                    distance_tolerance_m = 8;
static const double max_distance_m = CR_MAP_MAX_LOOKAHEAD_M, min_course_speed_m_s = 2;
static const double relative_distance_tolerance = .1, turn_sign_threshold_deg = 15;
static const double node_tolerance_m = .0001, along_tolerance_m = 1;
static const uint64_t freshness_ms = CP_NAV_FRESH_MS;
enum { LAST_MATCH_DRIVING_STYLE = 4 };

static double delta(double a, double b) {
    double d = fmod(a - b + 180, 360);
    return (d < 0 ? d + 360 : d) - 180;
}
static double length(cr_map_point_t a, cr_map_point_t b) {
    return hypot(b.x - a.x, b.y - a.y);
}
static double course(cr_map_point_t a, cr_map_point_t b) {
    return atan2(b.x - a.x, b.y - a.y) * 180 / pi;
}
static int interior(const cr_map_graph_t *g, cr_map_point_t p) {
    return p.x > g->bounds[0] && p.y > g->bounds[1] && p.x < g->bounds[2] && p.y < g->bounds[3];
}
static int finite_point(cr_map_point_t p) {
    return isfinite(p.x) && isfinite(p.y);
}
static int fresh(uint64_t now, uint64_t at) {
    return now >= at && now - at <= freshness_ms;
}
static int valid_graph(const cr_map_graph_t *g) {
    if (!g || !g->edges || !g->count || g->count > CR_MAP_MAX_EDGES) {
        return 0;
    }
    for (size_t i = 0; i < 4; ++i) {
        if (!isfinite(g->bounds[i])) {
            return 0;
        }
    }
    if (g->bounds[0] >= g->bounds[2] || g->bounds[1] >= g->bounds[3]) {
        return 0;
    }
    for (size_t i = 0; i < g->count; ++i) {
        const cr_map_edge_t *e = g->edges + i;
        if (!e->points || e->count < 2 || e->nodes[0] == e->nodes[1] ||
            e->road_class >= CR_STOCK_KDK_ROAD_CLASSES) {
            return 0;
        }
        for (size_t j = 0; j < e->count; ++j) {
            if (!finite_point(e->points[j]) || (j && length(e->points[j - 1], e->points[j]) <= 0)) {
                return 0;
            }
        }
        for (size_t j = 0; j < i; ++j) {
            const cr_map_edge_t *other = g->edges + j;
            if (e->id == other->id) {
                return 0;
            }
            for (unsigned a = 0; a < 2; ++a) {
                for (unsigned b = 0; b < 2; ++b) {
                    if (e->nodes[a] == other->nodes[b] &&
                        length(e->points[a ? e->count - 1 : 0],
                               other->points[b ? other->count - 1 : 0]) > node_tolerance_m) {
                        return 0;
                    }
                }
            }
        }
    }
    return 1;
}
static cr_map_match_t decline(cr_map_match_reason_t reason) {
    cr_map_match_t result;
    memset(&result, 0, sizeof(result));
    result.reason = reason;
    return result;
}
static double outward(const cr_map_edge_t *e, unsigned end) {
    return end ? course(e->points[e->count - 1], e->points[e->count - 2])
               : course(e->points[0], e->points[1]);
}
static int assign_side(const maneuver_state_t *m, const double *angles, unsigned count,
                       unsigned side, unsigned *visited, int *assigned) {
    for (unsigned i = 0; i < count; ++i) {
        if ((*visited & (1u << i)) ||
            fabs(delta(m->junction_angles[side], angles[i])) > angle_tolerance_deg) {
            continue;
        }
        *visited |= 1u << i;
        if (assigned[i] < 0 ||
            assign_side(m, angles, count, (unsigned)assigned[i], visited, assigned)) {
            assigned[i] = (int)side;
            return 1;
        }
    }
    return 0;
}
static int sides_match(const maneuver_state_t *m, const double *angles, unsigned count) {
    int assigned[CR_MAP_MAX_APPROACHES];
    for (unsigned i = 0; i < count; ++i) {
        assigned[i] = -1;
    }
    for (unsigned side = 0; side < (unsigned)m->junction_angle_count; ++side) {
        unsigned visited = 0;
        if (!assign_side(m, angles, count, side, &visited, assigned)) {
            return 0;
        }
    }
    return 1;
}
static cr_map_match_reason_t match_position(const cr_map_graph_t *g, const cr_map_guidance_t *s,
                                            const cr_map_edge_t **selected, unsigned *selected_end,
                                            double *selected_remaining) {
    const cr_map_edge_t *entry = NULL;
    unsigned end = 0;
    double remaining = 0, best_distance = INFINITY;
    if (!s->fix_valid || !finite_point(s->position) || !isfinite(s->course_deg) ||
        s->course_deg < 0 || s->course_deg >= 360 || !isfinite(s->speed_m_s) ||
        s->speed_m_s < min_course_speed_m_s) {
        return (CR_MAP_NO_POSITION);
    }
    if (!valid_graph(g)) {
        return (CR_MAP_INVALID_GRAPH);
    }
    if (!interior(g, s->position)) {
        return (CR_MAP_NO_POSITION);
    }
    /* Multiple plausible roads decline, even if one has a slightly better score.
     * A road style is only a conservative filter, never an access-right claim. */
    for (size_t i = 0; i < g->count; ++i) {
        const cr_map_edge_t *e = g->edges + i;
        if (e->road_class > LAST_MATCH_DRIVING_STYLE) {
            continue;
        }
        double prefix = 0, total = 0;
        for (size_t j = 1; j < e->count; ++j) {
            total += length(e->points[j - 1], e->points[j]);
        }
        for (size_t j = 1; j < e->count; ++j) {
            cr_map_point_t a = e->points[j - 1], b = e->points[j];
            double segment = length(a, b), dx = b.x - a.x, dy = b.y - a.y;
            double t =
                ((s->position.x - a.x) * dx + (s->position.y - a.y) * dy) / (segment * segment);
            if (t >= 0 && t <= 1) {
                cr_map_point_t p = {a.x + t * dx, a.y + t * dy};
                double distance = length(s->position, p), heading = course(a, b);
                unsigned to = fabs(delta(s->course_deg, heading)) <= course_tolerance_deg ? 1 : 0;
                if (distance <= position_tolerance_m &&
                    fabs(delta(s->course_deg, heading + (to ? 0 : 180))) <= course_tolerance_deg) {
                    double along = prefix + t * segment;
                    double ahead = to ? total - along : along;
                    if (entry &&
                        (entry != e || end != to || fabs(remaining - ahead) > along_tolerance_m)) {
                        return (CR_MAP_AMBIGUOUS_POSITION);
                    }
                    if (!entry || distance < best_distance) {
                        entry = e;
                        end = to;
                        remaining = ahead;
                        best_distance = distance;
                    }
                }
            }
            prefix += segment;
        }
    }
    if (!entry) {
        return CR_MAP_NO_POSITION;
    }
    *selected = entry;
    *selected_end = end;
    *selected_remaining = remaining;
    return CR_MAP_MATCHED;
}
cr_map_road_match_t cr_map_match_road(const cr_map_graph_t *g, const cr_map_guidance_t *s) {
    cr_map_road_match_t result = {0};
    result.reason = CR_MAP_NO_GUIDANCE;
    if (!s || !s->active || !s->route_generation || !s->maneuver_generation) {
        return result;
    }
    result.reason = CR_MAP_STALE;
    if (!s->fix_ms || !fresh(s->now_ms, s->fix_ms)) {
        return result;
    }
    const cr_map_edge_t *edge = NULL;
    unsigned end;
    double remaining;
    result.reason = match_position(g, s, &edge, &end, &remaining);
    if (result.reason == CR_MAP_MATCHED) {
        result.edge_id = edge->id;
        result.road_class = edge->road_class;
    }
    return result;
}
static int compatible_exit(double turn, double requested) {
    return fabs(delta(turn, requested)) <= angle_tolerance_deg &&
           (fabs(requested) < turn_sign_threshold_deg || turn * requested > 0);
}

/* An early junction can be passed only if the graph offers one plausible
 * straight continuation. Scan all approaches, including ones beyond the
 * diagnostic and diagram limits. */
static const cr_map_edge_t *straight_continuation(const cr_map_graph_t *g,
                                                  const cr_map_edge_t *entry, uint32_t node,
                                                  double incoming, unsigned *end) {
    const cr_map_edge_t *next = NULL;
    for (size_t i = 0; i < g->count; ++i) {
        const cr_map_edge_t *edge = g->edges + i;
        if (edge == entry || edge->road_class > LAST_MATCH_DRIVING_STYLE) {
            continue;
        }
        for (unsigned k = 0; k < 2; ++k) {
            if (edge->nodes[k] == node &&
                fabs(delta(outward(edge, k), incoming)) <= angle_tolerance_deg) {
                if (next) {
                    return NULL;
                }
                next = edge;
                *end = 1 - k;
            }
        }
    }
    return next;
}

static double edge_length(const cr_map_edge_t *edge) {
    double metres = 0;
    for (size_t i = 1; i < edge->count; ++i) {
        metres += length(edge->points[i - 1], edge->points[i]);
    }
    return metres;
}

static cr_map_match_t match_junction(const cr_map_edge_t *const *approaches, const unsigned *ends,
                                     unsigned count, const cr_map_edge_t *entry, uint32_t node,
                                     double incoming, double remaining, const cr_map_guidance_t *s,
                                     cr_map_match_trace_t *trace) {
    const maneuver_state_t *m = &s->maneuver;
    if (count > CR_MAP_MAX_APPROACHES) {
        if (trace) {
            trace->check = CR_MAP_CHECK_BRANCH_LIMIT;
        }
        return decline(CR_MAP_TOPOLOGY_MISMATCH);
    }
    if (count < (unsigned)m->junction_angle_count + 2) {
        if (trace) {
            trace->check = CR_MAP_CHECK_BRANCH_COUNT;
        }
        return decline(CR_MAP_TOPOLOGY_MISMATCH);
    }
    cr_map_match_t result = decline(CR_MAP_TOPOLOGY_MISMATCH);
    unsigned matches = 0;
    cr_map_check_t check = CR_MAP_CHECK_EXIT_ANGLE;
    for (unsigned i = 0; i < count; ++i) {
        if (approaches[i] == entry || approaches[i]->road_class > LAST_MATCH_DRIVING_STYLE) {
            continue;
        }
        double turn = delta(outward(approaches[i], ends[i]), incoming);
        if (!compatible_exit(turn, m->exit_angle)) {
            continue;
        }
        check = CR_MAP_CHECK_SIDE_ANGLES;
        double angles[CR_MAP_MAX_APPROACHES];
        unsigned sides = 0;
        for (unsigned j = 0; j < count; ++j) {
            if (j != i && approaches[j] != entry) {
                angles[sides++] = delta(outward(approaches[j], ends[j]), incoming);
            }
        }
        if (!sides_match(m, angles, sides)) {
            continue;
        }
        if (++matches > 1) {
            return decline(CR_MAP_AMBIGUOUS_MANEUVER);
        }
        result.reason = CR_MAP_MATCHED;
        result.node_id = node;
        result.incoming_edge_id = entry->id;
        result.outgoing_edge_id = approaches[i]->id;
        result.route_generation = s->route_generation;
        result.maneuver_generation = s->maneuver_generation;
        result.distance_m = remaining;
        result.incoming_course_deg = fmod(incoming + 360, 360);
    }
    if (trace && result.reason == CR_MAP_TOPOLOGY_MISMATCH) {
        trace->check = check;
    }
    return result;
}

cr_map_match_t cr_map_match_traced(const cr_map_graph_t *g, const cr_map_guidance_t *s,
                                   cr_map_match_trace_t *trace) {
    const cr_map_edge_t *entry = NULL;
    unsigned end = 0;
    double remaining = 0;
    if (trace) {
        memset(trace, 0, sizeof(*trace));
    }
    if (!s || !s->active || !s->route_generation || !s->maneuver_generation) {
        return decline(CR_MAP_NO_GUIDANCE);
    }
    if (!fresh(s->now_ms, s->fix_ms) || !fresh(s->now_ms, s->distance_ms)) {
        return decline(CR_MAP_STALE);
    }
    const maneuver_state_t *m = &s->maneuver;
    if ((m->icon != ICON_TURN && m->icon != ICON_APPROACH) || !s->has_exit_angle ||
        !isfinite(m->exit_angle) || fabs(m->exit_angle) > 180 || m->junction_angle_count < 0 ||
        m->junction_angle_count > CR_MAP_MAX_APPROACHES - 2 ||
        (!s->has_junction_angles && m->junction_angle_count != 0) ||
        (m->icon == ICON_APPROACH && m->exit_angle != 0) || !isfinite(s->distance_m) ||
        s->distance_m < 0 || s->distance_m > max_distance_m) {
        return decline(CR_MAP_UNSUPPORTED_MANEUVER);
    }
    for (int i = 0; i < m->junction_angle_count; ++i) {
        if (!isfinite(m->junction_angles[i]) || fabs(m->junction_angles[i]) > 180) {
            return decline(CR_MAP_UNSUPPORTED_MANEUVER);
        }
    }
    cr_map_match_reason_t position_reason = match_position(g, s, &entry, &end, &remaining);
    if (position_reason != CR_MAP_MATCHED) {
        return decline(position_reason);
    }
    const double tolerance =
        fmax(distance_tolerance_m, s->distance_m * relative_distance_tolerance);
    const double earliest = s->distance_m - tolerance;
    const double latest = fmin(max_distance_m, s->distance_m + tolerance);
    cr_map_match_reason_t rejected = CR_MAP_NO_JUNCTION;
    cr_map_match_t accepted = {0};
    cr_map_match_trace_t accepted_trace;
    uint32_t visited[CR_MAP_MAX_EDGES];
    for (size_t hop = 0; hop < g->count; ++hop) {
        uint32_t node = entry->nodes[end];
        for (size_t i = 0; i < hop; ++i) {
            if (visited[i] == node) {
                return decline(accepted.reason == CR_MAP_MATCHED ? CR_MAP_AMBIGUOUS_MANEUVER
                                                                 : rejected);
            }
        }
        visited[hop] = node;
        cr_map_point_t p = entry->points[end ? entry->count - 1 : 0];
        const cr_map_edge_t *approaches[CR_MAP_TRACE_BRANCHES];
        unsigned ends[CR_MAP_TRACE_BRANCHES], count = 0;
        if (!interior(g, p)) {
            break;
        }
        for (size_t i = 0; i < g->count && count < CR_MAP_TRACE_BRANCHES; ++i) {
            for (unsigned k = 0; k < 2; ++k) {
                if (g->edges[i].nodes[k] == node && count < CR_MAP_TRACE_BRANCHES) {
                    approaches[count] = g->edges + i;
                    ends[count++] = k;
                }
            }
        }
        if (count < 2) {
            break;
        }
        if (count == 2) {
            unsigned next = approaches[0] == entry ? 1 : 0;
            entry = approaches[next];
            end = 1 - ends[next];
            if (entry->road_class > LAST_MATCH_DRIVING_STYLE) {
                break;
            }
            remaining += edge_length(entry);
            if (remaining > latest) {
                if (remaining > max_distance_m && rejected == CR_MAP_NO_JUNCTION &&
                    accepted.reason != CR_MAP_MATCHED) {
                    rejected = CR_MAP_DISTANCE_MISMATCH;
                    if (trace) {
                        trace->check = CR_MAP_CHECK_LOOKAHEAD;
                        trace->node_id = entry->nodes[end];
                        trace->map_distance_m = remaining;
                        trace->distance_tolerance_m = latest;
                    }
                }
                break;
            }
            continue;
        }
        double incoming = outward(entry, end) + 180;
        if (trace) {
            trace->check = CR_MAP_CHECK_NONE;
            trace->node_id = node;
            trace->map_distance_m = remaining;
            trace->distance_tolerance_m = tolerance;
            trace->branch_count = count;
            for (unsigned i = 0; i < count; ++i) {
                cr_map_branch_trace_t *branch = &trace->branches[i];
                branch->edge_id = approaches[i]->id;
                branch->road_class = approaches[i]->road_class;
                branch->incoming = approaches[i] == entry;
                branch->angle_deg = delta(outward(approaches[i], ends[i]), incoming);
                branch->exit_compatible = !branch->incoming &&
                                          branch->road_class <= LAST_MATCH_DRIVING_STYLE &&
                                          compatible_exit(branch->angle_deg, m->exit_angle);
            }
        }
        if (remaining > latest) {
            if (trace) {
                trace->check = CR_MAP_CHECK_DISTANCE;
            }
            return decline(CR_MAP_DISTANCE_MISMATCH);
        }
        if (remaining < earliest) {
            rejected = CR_MAP_DISTANCE_MISMATCH;
            if (trace) {
                trace->check = CR_MAP_CHECK_DISTANCE;
            }
        } else {
            cr_map_match_t match =
                match_junction(approaches, ends, count, entry, node, incoming, remaining, s, trace);
            if (match.reason == CR_MAP_AMBIGUOUS_MANEUVER ||
                (match.reason == CR_MAP_MATCHED && accepted.reason == CR_MAP_MATCHED)) {
                return decline(CR_MAP_AMBIGUOUS_MANEUVER);
            }
            if (match.reason == CR_MAP_MATCHED) {
                accepted = match;
                if (trace) {
                    accepted_trace = *trace;
                }
            } else {
                rejected = match.reason;
            }
        }
        entry = straight_continuation(g, entry, node, incoming, &end);
        if (!entry) {
            break;
        }
        remaining += edge_length(entry);
        if (remaining > latest) {
            break;
        }
        if (trace) {
            ++trace->passed_junctions;
        }
    }
    if (accepted.reason == CR_MAP_MATCHED) {
        if (trace) {
            *trace = accepted_trace;
        }
        return accepted;
    }
    return decline(rejected);
}

cr_map_match_t cr_map_match(const cr_map_graph_t *g, const cr_map_guidance_t *s) {
    return cr_map_match_traced(g, s, NULL);
}
