#include "stock_psf_scene.h"
#include <math.h>
#include <string.h>

static const double diagram_reach_psf = 140, pi = 3.14159265358979323846;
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
        const cr_map_edge_t *next = NULL;
        unsigned degree = 0;
        for (size_t i = 0; i < area->graph.count; ++i) {
            if (area->edges[i].nodes[0] == at || area->edges[i].nodes[1] == at) {
                ++degree;
                if (area->edges + i != edge) {
                    next = area->edges + i;
                }
            }
        }
        if (degree != 2 || !next || next->road_class != edge->road_class) {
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
