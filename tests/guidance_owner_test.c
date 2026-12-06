#include "../src/carplay_manager/navigation/guidance.h"
#include "../src/common/navigation/stock_psf_provider.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
static unsigned get_calls, stops;
static unsigned map_roads = 2;
static cr_lane_guidance_t map_lanes;
static cr_nav_snapshot_t last_query;
cr_stock_psf_provider_t *cr_stock_psf_provider_create(void) {
    return (cr_stock_psf_provider_t *)&get_calls;
}
void cr_stock_psf_provider_destroy(cr_stock_psf_provider_t *p) {
    if (p) {
        ++stops;
    }
}
void cr_stock_psf_provider_submit(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *s,
                                  uint64_t now) {
    (void)p;
    (void)s;
    (void)now;
}
int cr_stock_psf_provider_road(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *s, uint64_t now,
                               cr_stock_road_style_t *o) {
    (void)p;
    if (!s->fix.valid || !s->fix.observed_ms || now - s->fix.observed_ms > CP_NAV_FRESH_MS) {
        return 0;
    }
    memset(o, 0, sizeof(*o));
    o->valid = 1;
    o->road_class = 3;
    o->source_epoch = s->fix.source_epoch;
    o->fix_ms = s->fix.observed_ms;
    o->route_generation = s->route_generation;
    o->maneuver_generation = s->maneuver_generation;
    return 1;
}
int cr_stock_psf_provider_get(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *s, uint64_t now,
                              cr_stock_psf_scene_t *o) {
    (void)p;
    ++get_calls;
    last_query = *s;
    if (!s->fix.valid || !s->fix.observed_ms || now - s->fix.observed_ms > CP_NAV_FRESH_MS) {
        return 0;
    }
    memset(o, 0, sizeof(*o));
    o->key = 99;
    o->count = map_roads;
    o->node_id = 42;
    o->lane_fallback = map_lanes;
    o->route_generation = s->route_generation;
    o->maneuver_generation = s->maneuver_generation;
    return 1;
}
int main(void) {
    struct rgd_state *s = calloc(1, sizeof(*s));
    assert(s);
    s->have_update = 1;
    s->emitted_route_state = IAP2_RGD_ROUTE_SET;
    s->route_generation = 10;
    s->current_list_count = 1;
    s->current_list[0] = 123;
    s->slot_index[0] = 123;
    s->slot_version[0] = 8;
    s->slot_cache[0].present = RGD_MAN_TYPE | RGD_MAN_EXIT_ANGLE;
    s->slot_cache[0].type = IAP2_RGD_MT_LEFT_TURN;
    s->slot_cache[0].exit_angle = -90;
    s->fix.valid = 1;
    s->fix.source_epoch = 5;
    s->fix.observed_ms = 1000;
    s->distance_observed_ms = 1000;
    s->update_cache.present = RGD_UPD_DIST_TO_MANEUVER;
    s->update_cache.dist_to_maneuver = 50;
    cp_guidance_t *g = cp_guidance_create();
    assert(g);
    const cp_scene_decision_t *d = cp_guidance_update(g, s, 1000);
    assert(d->active && d->route == 10 && d->maneuver == 9 && d->map.key == 99 && d->style.valid);
    s->update_cache.present |= RGD_UPD_LANE_INDEX | RGD_UPD_LANE_SHOWING;
    s->update_cache.lane_index = 7;
    s->update_cache.lane_showing = 1;
    s->lane_slot_index[2] = 7;
    s->lane_cache[2].index = 7;
    s->lane_cache[2].lane_count = 1;
    s->lane_cache[2].complete = 1;
    s->lane_cache[2].lanes[0].position = 2;
    s->lane_cache[2].lanes[0].status = 2;
    s->lane_cache[2].lanes[0].direction = -90;
    s->lane_cache[2].lanes[0].angle_count = 1;
    s->lane_cache[2].lanes[0].angles[0] = -90;
    d = cp_guidance_update(g, s, 1000);
    assert(d->map.key == 99 && d->lanes.event_index == 7 && d->lanes.showing && d->lanes.complete);
    assert(d->lanes.count == 1 && d->lanes.lanes[0].primary == -90 &&
           d->lanes.lanes[0].position == 2);
    s->update_cache.lane_index = 8;
    d = cp_guidance_update(g, s, 1000);
    assert(!d->lanes.count && d->lanes.event_index == -1 && d->map.key == 99);
    unsigned before = get_calls;
    s->fix.valid = 0;
    d = cp_guidance_update(g, s, 10000);
    assert(d->map.key == 99 && d->style.valid &&
           get_calls == before); /* GPS expiry does not change the junction. */
    s->slot_cache[0].exit_angle = -45;
    d = cp_guidance_update(g, s, 10001);
    assert(!d->map.key);
    s->fix.valid = 1;
    s->fix.observed_ms = 10002;
    d = cp_guidance_update(g, s, 10002);
    assert(d->map.key == 99);
    s->slot_version[0] = 9;
    s->fix.valid = 0;
    d = cp_guidance_update(g, s, 10003);
    assert(d->maneuver == 10 && !d->map.key);
    s->fix.valid = 1;
    s->fix.observed_ms = 10004;
    s->slot_cache[0].present = RGD_MAN_TYPE;
    s->slot_cache[0].type = IAP2_RGD_MT_FOLLOW_ROAD;
    s->update_cache.lane_index = 7;
    s->lane_cache[2].lanes[0].direction = 0;
    s->lane_cache[2].lanes[0].angles[0] = 0;
    d = cp_guidance_update(g, s, 10004);
    /* One lane, one direction: no stock model, so no identifiers and no
     * ExitView, which the renderer draws from the general identifier. */
    assert(d->view == CP_VIEW_KDK && !d->exit_direction && !d->exit_recommended &&
           d->lanes.count == 1);
    assert(!d->exit_identifiers.general[0] && !d->exit_identifiers.reduced[0]);
    s->update_cache.lane_showing = 0;
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_KDK && !d->exit_direction && !d->exit_recommended);
    assert(!d->exit_identifiers.general[0] && !d->exit_identifiers.reduced[0]);
    s->update_cache.lane_showing = 1;
    s->slot_cache[0].present |= RGD_MAN_EXIT_ANGLE;
    s->slot_cache[0].exit_angle = 90;
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_KDK && !d->exit_direction && !d->exit_recommended);
    s->slot_cache[0].present = RGD_MAN_TYPE | RGD_MAN_JUNCTION_TYPE;
    s->slot_cache[0].junction_type = IAP2_RGD_JUNCTION_ROUNDABOUT;
    d = cp_guidance_update(g, s, 10004);
    assert(!d->exit_recommended && d->view != CP_VIEW_EXIT);
    s->slot_cache[0].present = RGD_MAN_TYPE;
    s->slot_cache[0].type = IAP2_RGD_MT_STRAIGHT_AHEAD;
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_KDK && !d->exit_direction && !d->exit_recommended);
    /* Dedicated side exit and a straight continuation come from the same lane event. */
    s->fix.valid = 0;
    s->slot_cache[0].present = RGD_MAN_TYPE | RGD_MAN_EXIT_ANGLE;
    s->slot_cache[0].type = IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT;
    s->slot_cache[0].exit_angle = 45;
    s->lane_cache[2].lane_count = 3;
    for (unsigned i = 0; i < 3; ++i) {
        s->lane_cache[2].lanes[i].position = i;
        s->lane_cache[2].lanes[i].status = i == 2 ? 2 : 1;
        s->lane_cache[2].lanes[i].direction = i == 2 ? 45 : 0;
        s->lane_cache[2].lanes[i].angle_count = 1;
        s->lane_cache[2].lanes[i].angles[0] = s->lane_cache[2].lanes[i].direction;
    }
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_EXIT && d->exit_recommended == 4 && d->exit_directions[0] == 8 &&
           d->exit_directions[2] == 10);
    assert(!strcmp(d->exit_identifiers.general, "80-0903-1800-2810") &&
           !strcmp(d->exit_identifiers.reduced, "80-0901-1800-2810"));
    assert(d->diagram.valid && d->diagram.exit_angle == 45 && d->diagram.count == 1 &&
           d->diagram.sides[0] == 0);
    s->lane_cache[2].lanes[2].angle_count = 2;
    s->lane_cache[2].lanes[2].angles[1] = 0;
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_EXIT && d->exit_secondary[2] == 8 && d->exit_direction == 10);
    assert(!strcmp(d->exit_identifiers.general, "80-0903-0800-1810-2820") &&
           !strcmp(d->exit_identifiers.reduced, "80-0901-0800-1810-2820"));
    s->fix.valid = 1;
    s->fix.observed_ms = 10004;
    map_roads = 4;
    d = cp_guidance_update(g, s, 10004);
    assert(d->map.key == 99 && d->map.count == 4 && d->view == CP_VIEW_KDK && !d->exit_recommended);
    assert(!d->exit_identifiers.general[0]);
    s->fix.valid = 0;
    /* The photo: an ordinary left turn retains a separate straight road. */
    s->slot_cache[0].type = IAP2_RGD_MT_LEFT_TURN;
    s->slot_cache[0].exit_angle = -90;
    s->lane_cache[2].lane_count = 2;
    s->lane_cache[2].lanes[0].status = 2;
    s->lane_cache[2].lanes[0].direction = s->lane_cache[2].lanes[0].angles[0] = -90;
    d = cp_guidance_update(g, s, 10004);
    assert(!d->map.key && d->view == CP_VIEW_KDK && !d->exit_recommended);
    assert(d->diagram.exit_angle == -90 && d->diagram.count == 1 && d->diagram.sides[0] == 0);
    assert((last_query.flags & CR_NAV_HAS_SIDES) && last_query.maneuver.junction_angle_count == 1 &&
           last_query.maneuver.junction_angles[0] == 0);
    s->slot_cache[0].present = RGD_MAN_TYPE; /* highlighted arrow supplies missing selected angle */
    d = cp_guidance_update(g, s, 10004);
    assert(d->diagram.valid && d->diagram.exit_angle == -90 && d->diagram.sides[0] == 0);
    s->update_cache.lane_showing = 0;
    d = cp_guidance_update(g, s, 10004);
    assert(d->diagram.count == 1 && d->diagram.sides[0] == 0);

    /* A matched map split fills an absent panel and is owned by this maneuver. */
    map_roads = 3;
    map_lanes = (cr_lane_guidance_t){
        .event_index = -1,
        .count = 2,
        .showing = 1,
        .complete = 1,
        .lanes = {{.position = 0,
                   .status = CR_LANE_POSSIBLE,
                   .primary = 0,
                   .angle_count = 1,
                   .angles = {0}},
                  {.position = 1,
                   .status = CR_LANE_RECOMMENDED,
                   .primary = 45,
                   .angle_count = 2,
                   .angles = {45, 0}}},
    };
    s->fix.valid = 1;
    s->slot_version[0]++;
    s->slot_cache[0].present = RGD_MAN_TYPE | RGD_MAN_EXIT_ANGLE | RGD_MAN_JUNCTION_ANGLES;
    s->slot_cache[0].type = IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT;
    s->slot_cache[0].exit_angle = 45;
    s->slot_cache[0].junction_angle_count = 1;
    s->slot_cache[0].junction_angles[0] = 0;
    s->update_cache.present &= ~(RGD_UPD_LANE_INDEX | RGD_UPD_LANE_SHOWING);
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_EXIT && d->exit_recommended == 2 && d->lanes.count == 2 &&
           d->lanes.event_index == -1 && d->exit_secondary[1] == CP_EXIT_DIRECTION_STRAIGHT);
    s->update_cache.present |= RGD_UPD_LANE_SHOWING;
    s->update_cache.lane_showing = 0;
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_KDK && !d->lanes.count);
    s->update_cache.present |= RGD_UPD_LANE_INDEX;
    s->update_cache.lane_index = 7;
    s->update_cache.lane_showing = 1;
    d = cp_guidance_update(g, s, 10004);
    assert(d->lanes.event_index == 7 && d->lanes.lanes[0].primary == -90);
    s->update_cache.present &= ~(RGD_UPD_LANE_INDEX | RGD_UPD_LANE_SHOWING);
    s->slot_version[0]++;
    s->slot_cache[0].type = IAP2_RGD_MT_STRAIGHT_AHEAD;
    s->slot_cache[0].exit_angle = 0;
    s->slot_cache[0].junction_angles[0] = 45;
    map_lanes.lanes[0].status = CR_LANE_RECOMMENDED;
    map_lanes.lanes[1].primary = 0;
    map_lanes.lanes[1].angles[0] = 0;
    map_lanes.lanes[1].angles[1] = 45;
    d = cp_guidance_update(g, s, 10004);
    assert(d->view == CP_VIEW_EXIT && d->exit_recommended == 3 &&
           d->exit_direction == CP_EXIT_DIRECTION_STRAIGHT &&
           d->exit_secondary[1] == CP_EXIT_SIDE_DIRECTION_LAST);
    s->slot_version[0]++;
    s->fix.valid = 0;
    d = cp_guidance_update(g, s, 10004);
    assert(!d->map.key && !d->lanes.count);
    s->emitted_route_state = IAP2_RGD_ROUTE_NO_ROUTE;
    d = cp_guidance_update(g, s, 10004);
    assert(!d->active && !d->map.key && !d->style.valid);
    cp_guidance_destroy(g);
    assert(stops == 1);
    free(s);
    puts("Manager guidance: shared ownership, GPS-independent pin, geometry/owner/route withdrawal "
         "passed");
    return 0;
}
