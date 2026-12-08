#include "guidance.h"
#include "view_selection.h"
#include "../../common/navigation/stock_psf_provider.h"
#include "../../common/navigation/nav_context.h"
#include "../../common/navigation/exit_junction.h"
#include "../../common/async_log.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
struct cp_guidance {
    cr_stock_psf_provider_t *provider;
    cp_scene_decision_t decision;
    cr_nav_snapshot_t phone;
    cr_stock_psf_scene_t candidate;
    unsigned phone_type, have_phone;
    unsigned selection_known, last_available;
    cp_guidance_view_t last_view;
    cp_guidance_diagram_t last_diagram;
    cp_exit_identifiers_t last_exit_identifiers;
    cp_exit_junction_t junction;
    cr_lane_guidance_t last_lanes;
    const char *last_exit_stage;
    uint64_t last_route, last_maneuver;
    int32_t last_lane_event;
};
/* Worst case per lane: ",65535:255:-32768" and "/-32768" per angle. */
enum {
    GUIDANCE_LANE_LOG_BYTES = 24 + CR_LANE_ANGLE_CAPACITY * 8,
    GUIDANCE_PANEL_LOG_BYTES = 8 + CR_LANE_CAPACITY * GUIDANCE_LANE_LOG_BYTES
};
/* "showing/complete:position:status:primary/angles,...", for field diagnosis
 * of the lane panel the ExitView admission saw. */
static void describe_lanes(const cr_lane_guidance_t *l, char *out, size_t size) {
    size_t used = 0;
    int n = snprintf(out, size, "%u/%u", l->showing, l->complete);
    used = n > 0 && (size_t)n < size ? (size_t)n : size - 1;
    for (unsigned i = 0; i < l->count && i < CR_LANE_CAPACITY && used < size - 1; ++i) {
        const cr_lane_record_t *r = &l->lanes[i];
        n = snprintf(out + used, size - used, "%s%u:%u:%d", i ? "," : ":", r->position, r->status,
                     r->primary);
        used += n > 0 && (size_t)n < size - used ? (size_t)n : size - 1 - used;
        for (unsigned j = 0; j < r->angle_count && j < CR_LANE_ANGLE_CAPACITY && used < size - 1;
             ++j) {
            n = snprintf(out + used, size - used, "/%d", r->angles[j]);
            used += n > 0 && (size_t)n < size - used ? (size_t)n : size - 1 - used;
        }
    }
}
cp_guidance_t *cp_guidance_create(void) {
    cp_guidance_t *g = calloc(1, sizeof(*g));
    if (g) {
        g->provider = cr_stock_psf_provider_create();
    }
    return g;
}
void cp_guidance_destroy(cp_guidance_t *g) {
    if (g) {
        cr_stock_psf_provider_destroy(g->provider);
        free(g);
    }
}
static int ordinary(unsigned type) {
    switch (type) {
    case IAP2_RGD_MT_LEFT_TURN:
    case IAP2_RGD_MT_RIGHT_TURN:
    case IAP2_RGD_MT_STRAIGHT_AHEAD:
    case IAP2_RGD_MT_OFF_RAMP:
    case IAP2_RGD_MT_ON_RAMP:
    case IAP2_RGD_MT_START_ROUTE:
    case IAP2_RGD_MT_KEEP_LEFT:
    case IAP2_RGD_MT_KEEP_RIGHT:
    case IAP2_RGD_MT_EXIT_FERRY:
    case IAP2_RGD_MT_LEFT_TURN_AT_END:
    case IAP2_RGD_MT_RIGHT_TURN_AT_END:
    case IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT:
    case IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT:
    case IAP2_RGD_MT_SHARP_LEFT_TURN:
    case IAP2_RGD_MT_SHARP_RIGHT_TURN:
    case IAP2_RGD_MT_SLIGHT_LEFT_TURN:
    case IAP2_RGD_MT_SLIGHT_RIGHT_TURN:
    case IAP2_RGD_MT_CHANGE_HIGHWAY:
        return 1;
    default:
        return 0;
    }
}
static cp_guidance_view_t view_for(unsigned type) {
    if (type > IAP2_RGD_MT_CHANGE_HIGHWAY_RIGHT) {
        return CP_VIEW_FOLLOW;
    }
    switch (type) {
    case IAP2_RGD_MT_ARRIVE_END_OF_NAVIGATION:
    case IAP2_RGD_MT_ARRIVE_AT_DESTINATION:
    case IAP2_RGD_MT_ARRIVE_END_OF_DIRECTIONS:
    case IAP2_RGD_MT_ARRIVE_DESTINATION_LEFT:
    case IAP2_RGD_MT_ARRIVE_DESTINATION_RIGHT:
        return CP_VIEW_DESTINATION;
    case IAP2_RGD_MT_U_TURN:
    case IAP2_RGD_MT_START_ROUTE_WITH_U_TURN:
    case IAP2_RGD_MT_U_TURN_WHEN_POSSIBLE:
        return CP_VIEW_UTURN;
    case IAP2_RGD_MT_NO_TURN:
    case IAP2_RGD_MT_FOLLOW_ROAD:
    case IAP2_RGD_MT_ENTER_FERRY:
    case IAP2_RGD_MT_CHANGE_FERRY:
        return CP_VIEW_FOLLOW;
    default:
        return CP_VIEW_KDK;
    }
}
/* Physical order, left to right; positions must be distinct and adjacent. */
static int sort_lanes(cr_lane_guidance_t *l) {
    if (!l->showing || !l->complete || !l->count || l->count > CR_LANE_CAPACITY) {
        return 0;
    }
    for (unsigned i = 1; i < l->count; ++i) {
        for (unsigned j = i; j && l->lanes[j - 1].position > l->lanes[j].position; --j) {
            cr_lane_record_t t = l->lanes[j - 1];
            l->lanes[j - 1] = l->lanes[j];
            l->lanes[j] = t;
        }
    }
    for (unsigned i = 1; i < l->count; ++i) {
        if (l->lanes[i].position != l->lanes[i - 1].position + 1u) {
            return 0;
        }
    }
    return 1;
}
/* A recommended lane continues in the route direction. */
static int recommended_route(const cp_exit_junction_t *j) {
    for (unsigned i = 0; i < j->connection_count; ++i) {
        if (j->connections[i].forced) {
            return 1;
        }
    }
    return 0;
}
/* Every phone side road, except a half turn, is one of the lane arrows. */
static int junction_angles_covered(const maneuver_state_t *m, const cr_lane_guidance_t *lanes) {
    for (int i = 0; i < m->junction_angle_count; ++i) {
        float angle = m->junction_angles[i];
        int matched = angle == CP_SCENE_HALF_TURN_DEG || angle == -CP_SCENE_HALF_TURN_DEG;
        unsigned side = cp_exit_direction_of_angle((int)angle);
        for (unsigned j = 0; j < lanes->count && !matched; ++j) {
            const cr_lane_record_t *lane = &lanes->lanes[j];
            matched = side && cp_exit_direction_of_angle(lane->primary) == side;
            for (unsigned k = 0; k < lane->angle_count && !matched; ++k) {
                matched = side && cp_exit_direction_of_angle(lane->angles[k]) == side;
            }
        }
        if (!matched) {
            return 0;
        }
    }
    return 1;
}
const cp_scene_decision_t *cp_guidance_update(cp_guidance_t *g, const struct rgd_state *s,
                                              uint64_t now) {
    if (!g) {
        return NULL;
    }
    cr_nav_snapshot_t next;
    memset(&next, 0, sizeof(next));
    const struct rgd_maneuver *m = NULL;
    unsigned type = IAP2_RGD_MT_NO_TURN;
    int active =
        s->have_update && s->emitted_route_state == IAP2_RGD_ROUTE_SET && !s->zero_from_reroute;
    if (active && s->current_list_count) {
        for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
            if (s->slot_index[i] == s->current_list[0]) {
                m = s->slot_cache + i;
                next.route_generation = s->route_generation;
                next.maneuver_generation = s->slot_version[i] % RGD_VERSION_MODULUS + 1u;
                break;
            }
        }
    }
    if (m) {
        next.flags = CR_NAV_ACTIVE;
        next.fix = s->fix;
        next.distance_ms = s->distance_observed_ms;
        next.distance_m = (s->update_cache.present & RGD_UPD_DIST_TO_MANEUVER)
                              ? (int32_t)s->update_cache.dist_to_maneuver
                              : -1;
        if (m->present & RGD_MAN_TYPE) {
            type = m->type;
        }
        next.maneuver.icon = ordinary(type) ? ICON_TURN : ICON_APPROACH;
        if ((m->present & RGD_MAN_JUNCTION_TYPE) &&
            m->junction_type != IAP2_RGD_JUNCTION_INTERSECTION) {
            next.maneuver.icon = ICON_NONE;
        }
        if (!ordinary(type) && type != IAP2_RGD_MT_NO_TURN && type != IAP2_RGD_MT_FOLLOW_ROAD) {
            next.maneuver.icon = ICON_NONE;
        }
        next.maneuver.driving_side = (m->present & RGD_MAN_DRIVING_SIDE) ? m->driving_side : 0;
        if ((m->present & RGD_MAN_EXIT_ANGLE) || type == IAP2_RGD_MT_STRAIGHT_AHEAD) {
            next.flags |= CR_NAV_HAS_EXIT;
            next.maneuver.exit_angle = type == IAP2_RGD_MT_STRAIGHT_AHEAD ? 0 : m->exit_angle;
        }
        if (m->present & RGD_MAN_JUNCTION_ANGLES) {
            next.flags |= CR_NAV_HAS_SIDES;
            next.maneuver.junction_angle_count = m->junction_angle_count;
            for (unsigned i = 0; i < m->junction_angle_count; ++i) {
                next.maneuver.junction_angles[i] = m->junction_angles[i];
            }
        }
    }
    int changed = !g->have_phone || g->phone.route_generation != next.route_generation ||
                  g->phone.maneuver_generation != next.maneuver_generation ||
                  g->phone.flags != next.flags || g->phone_type != type ||
                  !cr_nav_same_geometry(&g->phone.maneuver, &next.maneuver) ||
                  g->phone.maneuver.driving_side != next.maneuver.driving_side;
    if (changed) {
        if (g->decision.map.key) {
            cp_log_printf("guidance: released route=%llu maneuver=%llu node=%u\n",
                          (unsigned long long)g->decision.route,
                          (unsigned long long)g->decision.maneuver, g->decision.map.node_id);
        }
        memset(&g->decision, 0, sizeof(g->decision));
        g->decision.route = next.route_generation;
        g->decision.maneuver = next.maneuver_generation;
        g->decision.active = !!(next.flags & CR_NAV_ACTIVE);
        g->decision.view = m ? view_for(type) : CP_VIEW_NONE;
    }
    g->phone = next;
    g->phone_type = type;
    g->have_phone = 1;
    memset(&g->decision.lanes, 0, sizeof(g->decision.lanes));
    g->decision.lanes.event_index = -1;
    if (g->decision.active && (s->update_cache.present & RGD_UPD_LANE_INDEX) &&
        s->update_cache.lane_index != RGD_SLOT_EMPTY) {
        for (unsigned slot = 0; slot < RGD_SLOT_COUNT; ++slot) {
            if (s->lane_slot_index[slot] != s->update_cache.lane_index) {
                continue;
            }
            const struct rgd_lane_guidance *lanes = s->lane_cache + slot;
            if (lanes->lane_count > CR_LANE_CAPACITY) {
                break;
            }
            cr_lane_guidance_t *out = &g->decision.lanes;
            out->event_index = lanes->index;
            out->count = lanes->lane_count;
            out->complete = lanes->complete;
            out->showing = (s->update_cache.present & RGD_UPD_LANE_SHOWING) &&
                           s->update_cache.lane_showing == 1;
            for (unsigned lane = 0; lane < out->count; ++lane) {
                out->lanes[lane].position = lanes->lanes[lane].position;
                out->lanes[lane].status = lanes->lanes[lane].status;
                out->lanes[lane].primary = lanes->lanes[lane].direction;
                out->lanes[lane].angle_count = lanes->lanes[lane].angle_count;
                memcpy(out->lanes[lane].angles, lanes->lanes[lane].angles,
                       sizeof(out->lanes[lane].angles));
            }
            break;
        }
    }
    int intersection = m && (!(m->present & RGD_MAN_JUNCTION_TYPE) ||
                             m->junction_type == IAP2_RGD_JUNCTION_INTERSECTION);
    if (g->decision.active && intersection) {
        int selected;
        if ((ordinary(type) || type == IAP2_RGD_MT_FOLLOW_ROAD || type == IAP2_RGD_MT_NO_TURN) &&
            cp_guidance_selected_angle(type, !!(next.flags & CR_NAV_HAS_EXIT),
                                       (int)next.maneuver.exit_angle, &g->decision.lanes,
                                       &selected)) {
            int sides[MAX_JUNCTION_ANGLES];
            unsigned count = (unsigned)next.maneuver.junction_angle_count;
            for (unsigned i = 0; i < count; ++i) {
                sides[i] = (int)next.maneuver.junction_angles[i];
            }
            if (g->decision.diagram.valid && g->decision.diagram.exit_angle == selected &&
                (!g->decision.lanes.showing || !g->decision.lanes.complete ||
                 !g->decision.lanes.count)) {
                /* Hidden lane overlays do not erase already supplied continuations. */
            } else {
                cp_guidance_diagram_t diagram;
                if (cp_guidance_resolve_diagram(selected, sides, count, &g->decision.lanes,
                                                &diagram)) {
                    g->decision.diagram = diagram;
                }
            }
        }
    }
    cr_nav_snapshot_t query = next;
    if (!(query.flags & CR_NAV_HAS_EXIT) && g->decision.diagram.valid &&
        g->decision.diagram.count && g->decision.diagram.exit_angle == 0 &&
        (type == IAP2_RGD_MT_FOLLOW_ROAD || type == IAP2_RGD_MT_NO_TURN)) {
        /* A phone lane plan can identify the straight continuation even when
         * a follow-road update omits its implicit zero exit angle. */
        query.flags |= CR_NAV_HAS_EXIT;
    }
    if ((query.flags & CR_NAV_HAS_EXIT) && g->decision.diagram.valid && g->decision.diagram.count) {
        query.flags |= CR_NAV_HAS_SIDES;
        query.maneuver.junction_angle_count = (int)g->decision.diagram.count;
        for (unsigned i = 0; i < g->decision.diagram.count; ++i) {
            query.maneuver.junction_angles[i] = (float)g->decision.diagram.sides[i];
        }
    }
    cr_stock_psf_provider_submit(g->provider, cr_nav_position_fresh(&query, now) ? &query : NULL,
                                 now);
    if (!g->decision.style.valid) {
        cr_stock_psf_provider_road(g->provider, &next, now, &g->decision.style);
    }
    if (!g->decision.map.key &&
        cr_stock_psf_provider_get(g->provider, &query, now, &g->candidate)) {
        g->decision.map = g->candidate;
        cp_log_printf("guidance: confirmed route=%llu maneuver=%llu node=%u key=%llu view=%u\n",
                      (unsigned long long)g->decision.route,
                      (unsigned long long)g->decision.maneuver, g->candidate.node_id,
                      (unsigned long long)g->candidate.key, g->decision.view);
    }
    unsigned available = g->decision.active ? CP_VIEW_AVAILABLE(CP_VIEW_FOLLOW) : 0;
    if (g->decision.active) {
        available |= CP_VIEW_AVAILABLE(view_for(type));
        if (g->decision.map.key) {
            available |= CP_VIEW_AVAILABLE(CP_VIEW_KDK);
        }
    }
    memset(&g->decision.exit_identifiers, 0, sizeof(g->decision.exit_identifiers));
    const char *exit_stage = !g->decision.active ? "inactive"
                             : !intersection     ? "junction-type"
                                                 : "lanes";
    /* The lane arrows are the ExitView evidence: a shown, complete panel with
     * a recommended lane, whatever the maneuver type, that the stock model
     * accepts. The renderer draws ExitView from the general identifier only. */
    int exit_route = 0;
    if (g->decision.active && intersection) {
        cr_lane_guidance_t lanes = g->decision.lanes;
        if (g->decision.map.lane_fallback.count &&
            !(s->update_cache.present & RGD_UPD_LANE_INDEX) &&
            (!(s->update_cache.present & RGD_UPD_LANE_SHOWING) || s->update_cache.lane_showing)) {
            lanes = g->decision.map.lane_fallback;
        }
        int route_angle;
        unsigned branches = 0;
        if (sort_lanes(&lanes)) {
            exit_stage = "route-angle";
            if (cp_guidance_selected_angle(type, !!(next.flags & CR_NAV_HAS_EXIT),
                                           (int)next.maneuver.exit_angle, &lanes, &route_angle)) {
                route_angle = cp_guidance_lane_route_angle(&lanes, route_angle);
                exit_route = route_angle;
                exit_stage = "lane-model";
                if (cp_exit_junction_from_lanes(&lanes, route_angle, &g->junction) &&
                    recommended_route(&g->junction)) {
                    exit_stage = "straight-only";
                    for (unsigned d = 0; d < CP_EXIT_DIRECTION_COUNT; ++d) {
                        branches += !!(g->junction.direction_mask & (1u << d));
                    }
                }
            }
        }
        if (branches && (type != IAP2_RGD_MT_STRAIGHT_AHEAD ||
                         g->junction.direction_mask != (1u << CP_EXIT_DIRECTION_STRAIGHT))) {
            g->decision.lanes = lanes;
            /* Richer confirmed axes stay in KDK; lanes must not hide a
             * straight continuation or another side road. */
            exit_stage = "map-axes";
            if (!g->decision.map.key || g->decision.map.count <= branches + 1u) {
                exit_stage = junction_angles_covered(&next.maneuver, &lanes) ? "identifier"
                                                                             : "junction-angles";
            }
            if (!strcmp(exit_stage, "identifier") &&
                cp_exit_identifiers_build(&g->junction, &g->decision.exit_identifiers) ==
                    CP_EXIT_IDENTIFIER_BUILT) {
                exit_stage = "built";
                available |= CP_VIEW_AVAILABLE(CP_VIEW_EXIT);
            } else {
                memset(&g->decision.exit_identifiers, 0, sizeof(g->decision.exit_identifiers));
            }
        }
    }
    g->decision.available_views = available;
    g->decision.view = cp_guidance_select_view(available);
    if (g->decision.view != CP_VIEW_EXIT) {
        memset(&g->decision.exit_identifiers, 0, sizeof(g->decision.exit_identifiers));
    }
    if (!g->selection_known || g->last_route != g->decision.route ||
        g->last_maneuver != g->decision.maneuver ||
        g->last_lane_event != g->decision.lanes.event_index || g->last_available != available ||
        g->last_view != g->decision.view ||
        memcmp(&g->last_diagram, &g->decision.diagram, sizeof(g->last_diagram)) ||
        memcmp(&g->last_lanes, &g->decision.lanes, sizeof(g->last_lanes)) ||
        g->last_exit_stage != exit_stage ||
        strcmp(g->last_exit_identifiers.general, g->decision.exit_identifiers.general) ||
        strcmp(g->last_exit_identifiers.reduced, g->decision.exit_identifiers.reduced)) {
        char sides[MAX_JUNCTION_ANGLES * 6 + 1] = "";
        size_t used = 0;
        for (unsigned i = 0; i < g->decision.diagram.count; ++i) {
            used += (size_t)snprintf(sides + used, sizeof(sides) - used, "%s%d", i ? "," : "",
                                     g->decision.diagram.sides[i]);
        }
        char panel[GUIDANCE_PANEL_LOG_BYTES];
        describe_lanes(&g->decision.lanes, panel, sizeof(panel));
        cp_log_printf("guidance: selection view=%u available=0x%x route=%llu maneuver=%llu "
                      "type=%u lanes=%u event=%d panel=%s diagram=%u selected=%d sides=[%s] "
                      "map-roads=%u exit-angle=%d exit-route=%d exit-stage=%s exitview=%s/%s\n",
                      g->decision.view, available, (unsigned long long)g->decision.route,
                      (unsigned long long)g->decision.maneuver, type, g->decision.lanes.count,
                      g->decision.lanes.event_index, panel, g->decision.diagram.valid,
                      g->decision.diagram.exit_angle, sides, (unsigned)g->decision.map.count,
                      (int)next.maneuver.exit_angle, exit_route, exit_stage,
                      g->decision.exit_identifiers.general, g->decision.exit_identifiers.reduced);
        g->selection_known = 1;
        g->last_available = available;
        g->last_view = g->decision.view;
        g->last_diagram = g->decision.diagram;
        g->last_exit_identifiers = g->decision.exit_identifiers;
        g->last_lanes = g->decision.lanes;
        g->last_exit_stage = exit_stage;
        g->last_route = g->decision.route;
        g->last_maneuver = g->decision.maneuver;
        g->last_lane_event = g->decision.lanes.event_index;
    }
    return &g->decision;
}
