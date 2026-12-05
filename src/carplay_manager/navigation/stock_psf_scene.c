#include "../../common/navigation/stock_psf_scene.h"
#include <math.h>
#include <string.h>

static const double diagram_reach_psf = 140, pi = 3.14159265358979323846;
static const cr_map_edge_t *continuation(const cr_stock_psf_area_t *area, const cr_map_edge_t *edge,
                                         uint32_t node, cr_map_point_t previous,
                                         cr_map_point_t end) {
    const cr_map_edge_t *next = NULL;
    double dx = end.x - previous.x, dy = end.y - previous.y;
    double length = hypot(dx, dy);
    unsigned degree = 0, candidates = 0;
    const cr_map_edge_t *only = NULL;
    for (size_t i = 0; i < area->graph.count; ++i) {
        const cr_map_edge_t *candidate = area->edges + i;
        if (candidate->nodes[0] != node && candidate->nodes[1] != node) {
            continue;
        }
        ++degree;
        if (candidate == edge || candidate->road_class != edge->road_class) {
            continue;
        }
        only = candidate;
        int forward = candidate->nodes[0] == node;
        cr_map_point_t a = candidate->points[forward ? 0 : candidate->count - 1];
        cr_map_point_t b = candidate->points[forward ? 1 : candidate->count - 2];
        double cx = b.x - a.x, cy = b.y - a.y;
        if (dx * cx + dy * cy >=
            length * hypot(cx, cy) * cos(CR_MAP_CONTINUATION_TOLERANCE_DEG * pi / 180)) {
            next = candidate;
            ++candidates;
        }
    }
    return degree == 2 ? only : candidates == 1 ? next : NULL;
}
static int path(const cr_stock_psf_area_t *area, const cr_map_edge_t *edge, uint32_t node,
                cr_map_point_t origin, double cosine, double sine, cr_stock_kdk_path_t *out) {
    double remaining = diagram_reach_psf;
    uint32_t from = node;
    out->count = 1;
    out->points[0] = (cr_stock_kdk_point_t){0, 0, 0};
    for (size_t hop = 0; hop < area->graph.count; ++hop) {
        int forward = edge->nodes[0] == from;
        for (size_t j = 1; j < edge->count; ++j) {
            cr_map_point_t a = edge->points[forward ? j - 1 : edge->count - j],
                           b = edge->points[forward ? j : edge->count - j - 1];
            double dx = (b.x - a.x) / area->ground_scale, dy = (b.y - a.y) / area->ground_scale,
                   length = hypot(dx, dy);
            if (length <= 0 || !isfinite(length) || out->count == CR_STOCK_KDK_MAX_POINTS) {
                return 0;
            }
            double f = fmin(1, remaining / length);
            double x = (a.x + f * (b.x - a.x) - origin.x) / area->ground_scale;
            double y = (a.y + f * (b.y - a.y) - origin.y) / area->ground_scale;
            out->points[out->count++] = (cr_stock_kdk_point_t){(float)(cosine * x - sine * y),
                                                               (float)(sine * x + cosine * y), 0};
            remaining -= f * length;
            if (remaining <= 1e-7) {
                return out->count >= 2;
            }
        }
        uint32_t at = edge->nodes[forward ? 1 : 0];
        cr_map_point_t end = edge->points[forward ? edge->count - 1 : 0];
        const double *bounds = area->graph.bounds;
        if (end.x <= bounds[0] || end.y <= bounds[1] || end.x >= bounds[2] || end.y >= bounds[3]) {
            return out->count >= 2;
        }
        cr_map_point_t previous = edge->points[forward ? edge->count - 2 : 1];
        const cr_map_edge_t *next = continuation(area, edge, at, previous, end);
        if (!next) {
            return out->count >= 2;
        }
        from = at;
        edge = next;
    }
    return 0;
}
int cr_stock_psf_scene_build(const cr_stock_psf_area_t *area, const cr_map_match_t *match,
                             const cr_nav_snapshot_t *source, cr_stock_psf_scene_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!area || !match || !source || match->reason != CR_MAP_MATCHED || area->ground_scale <= 0 ||
        match->route_generation != source->route_generation ||
        match->maneuver_generation != source->maneuver_generation) {
        return 0;
    }
    cr_map_point_t origin = {0, 0};
    int found = 0;
    for (size_t i = 0; i < area->graph.count; ++i) {
        if (area->edges[i].id == match->incoming_edge_id) {
            const cr_map_edge_t *e = area->edges + i;
            if (e->nodes[0] != match->node_id && e->nodes[1] != match->node_id) {
                return 0;
            }
            origin = e->points[e->nodes[0] == match->node_id ? 0 : e->count - 1];
            found = 1;
        }
    }
    if (!found) {
        return 0;
    }
    double theta = match->incoming_course_deg * pi / 180, cosine = cos(theta), sine = sin(theta);
    int entrance = 0, exit = 0;
    for (size_t i = 0; i < area->graph.count; ++i) {
        const cr_map_edge_t *e = area->edges + i;
        if (e->nodes[0] != match->node_id && e->nodes[1] != match->node_id) {
            continue;
        }
        if (out->count == CR_PSF_SCENE_ROADS || e->road_class >= CR_STOCK_KDK_ROAD_CLASSES) {
            goto failed;
        }
        cr_stock_kdk_road_t *r = out->roads + out->count;
        r->road_class = e->road_class;
        r->lane_count = 1;
        if (area->lane_numbers && e->nodes[0] != e->nodes[1]) {
            unsigned end = e->nodes[1] == match->node_id;
            const uint8_t *number = area->lane_numbers[i].endpoint[end];
            /* The terminal subedge is known. A disagreement between native
             * vectors needs independently established travel orientation. */
            if (number[0] && number[0] <= CR_LANE_CAPACITY && number[0] == number[1]) {
                r->lane_count = number[0];
            }
        }
        if (!path(area, e, match->node_id, origin, cosine, sine, &r->axis)) {
            goto failed;
        }
        if (e->id == match->incoming_edge_id) {
            out->entrance = out->count;
            entrance = 1;
        }
        if (e->id == match->outgoing_edge_id) {
            out->exit = out->count;
            exit = 1;
        }
        ++out->count;
    }
    if (!entrance || !exit || out->count < 3) {
        goto failed;
    }
    out->route_generation = source->route_generation;
    out->maneuver_generation = source->maneuver_generation;
    out->evidence_ms = source->fix.observed_ms < source->distance_ms ? source->fix.observed_ms
                                                                     : source->distance_ms;
    out->icon = (unsigned)source->maneuver.icon;
    out->node_id = match->node_id;
    out->entry_edge_id = match->incoming_edge_id;
    out->exit_edge_id = match->outgoing_edge_id;
    /* Output is zero-initialized before field assignment, including array tails;
     * hash only explicit semantic geometry, never padding or source timestamps. */
    uint64_t hash = UINT64_C(14695981039346656037);
    hash = (hash ^ out->count) * UINT64_C(1099511628211);
    hash = (hash ^ out->entrance) * UINT64_C(1099511628211);
    hash = (hash ^ out->exit) * UINT64_C(1099511628211);
    hash = (hash ^ out->icon) * UINT64_C(1099511628211);
    for (size_t i = 0; i < out->count; ++i) {
        hash = (hash ^ out->roads[i].axis.count) * UINT64_C(1099511628211);
        hash = (hash ^ out->roads[i].road_class) * UINT64_C(1099511628211);
        hash = (hash ^ out->roads[i].lane_count) * UINT64_C(1099511628211);
        const uint8_t *bytes = (const uint8_t *)out->roads[i].axis.points;
        for (size_t j = 0; j < out->roads[i].axis.count * sizeof(*out->roads[i].axis.points); ++j) {
            hash = (hash ^ bytes[j]) * UINT64_C(1099511628211);
        }
    }
    out->key = hash ? hash : 1;
    return 1;
failed:
    memset(out, 0, sizeof(*out));
    return 0;
}
void cr_stock_psf_scene_lane_split(cr_stock_psf_scene_t *scene,
                                   const cr_stock_psf_lane_split_t *split,
                                   const cr_map_match_trace_t *trace,
                                   const cr_nav_snapshot_t *source) {
    enum { SPLIT_ROADS = CR_PSF_SPLIT_BRANCHES + 1 };
    memset(&scene->lane_fallback, 0, sizeof(scene->lane_fallback));
    if (!scene->key || scene->route_generation != source->route_generation ||
        scene->maneuver_generation != source->maneuver_generation ||
        scene->node_id != trace->node_id || scene->count != SPLIT_ROADS ||
        trace->branch_count != SPLIT_ROADS ||
        (source->flags & (CR_NAV_HAS_EXIT | CR_NAV_HAS_SIDES)) !=
            (CR_NAV_HAS_EXIT | CR_NAV_HAS_SIDES) ||
        source->maneuver.junction_angle_count != 1) {
        return;
    }
    double selected = source->maneuver.exit_angle, side = source->maneuver.junction_angles[0];
    if (!isfinite(selected) || !isfinite(side) || selected <= -180 || selected >= 180 ||
        side <= -180 || side >= 180 || selected != (int)selected || side != (int)side ||
        selected == side) {
        return;
    }
    double actual[CR_PSF_SPLIT_BRANCHES];
    int16_t angles[CR_PSF_SPLIT_BRANCHES];
    unsigned selected_branch = CR_PSF_SPLIT_BRANCHES;
    for (unsigned i = 0; i < CR_PSF_SPLIT_BRANCHES; ++i) {
        const cr_map_branch_trace_t *branch = NULL;
        for (unsigned j = 0; j < trace->branch_count; ++j) {
            if (!trace->branches[j].incoming && trace->branches[j].edge_id == split->edge_id[i]) {
                if (branch) {
                    return;
                }
                branch = trace->branches + j;
            }
        }
        int chosen = split->edge_id[i] == scene->exit_edge_id;
        double angle = chosen ? selected : side;
        double other = chosen ? side : selected;
        if (!branch || !isfinite(branch->angle_deg) ||
            fabs(branch->angle_deg - angle) > CR_MAP_CONTINUATION_TOLERANCE_DEG ||
            fabs(branch->angle_deg - other) <= CR_MAP_CONTINUATION_TOLERANCE_DEG ||
            (chosen && selected_branch != CR_PSF_SPLIT_BRANCHES)) {
            return;
        }
        if (chosen) {
            selected_branch = i;
        }
        actual[i] = branch->angle_deg;
        angles[i] = (int16_t)angle;
    }
    unsigned left = actual[0] > actual[1], right = !left;
    unsigned left_lanes = split->members[left], right_lanes = split->members[right];
    unsigned all_lanes = (1u << CR_PSF_SPLIT_LANES) - 1;
    if (selected_branch == CR_PSF_SPLIT_BRANCHES || angles[left] >= angles[right] ||
        (left_lanes | right_lanes) != all_lanes || left_lanes == right_lanes ||
        !(left_lanes & 1u) || !(right_lanes & (1u << (CR_PSF_SPLIT_LANES - 1))) ||
        (left_lanes == all_lanes && angles[left]) || (right_lanes == all_lanes && angles[right])) {
        return;
    }
    cr_lane_guidance_t lanes = {
        .event_index = -1, .count = CR_PSF_SPLIT_LANES, .showing = 1, .complete = 1};
    for (unsigned i = 0; i < CR_PSF_SPLIT_LANES; ++i) {
        unsigned chosen = !!(split->members[selected_branch] & (1u << i));
        cr_lane_record_t *lane = lanes.lanes + i;
        lane->position = i;
        lane->status = chosen ? CR_LANE_RECOMMENDED : CR_LANE_POSSIBLE;
        lane->primary = (int16_t)(chosen ? selected : side);
        lane->angles[lane->angle_count++] = lane->primary;
        if ((left_lanes & right_lanes) & (1u << i)) {
            lane->angles[lane->angle_count++] = (int16_t)side;
        }
    }
    scene->lane_fallback = lanes;
}
