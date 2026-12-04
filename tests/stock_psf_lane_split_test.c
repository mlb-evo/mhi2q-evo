/* Saved P470 Basic through the same map matcher, lane reader and scene
 * transport used by the manager. The CarPlay fix and notice are synthetic. */
#include "../src/carplay_manager/navigation/stock_psf.c"
#include "../src/carplay_manager/navigation/view_selection.h"
#include "../src/common/iap2/route_guidance.h"
#include "../src/maneuver_render/stock_exit_scene.h"
#include <assert.h>

static void check_p470(cr_stock_psf_t *reader) {
    cr_nav_snapshot_t source = {0};
    source.route_generation = 7;
    source.maneuver_generation = 8;
    source.flags = CR_NAV_ACTIVE | CR_NAV_HAS_EXIT | CR_NAV_HAS_SIDES;
    source.fix = (struct cp_nav_fix){1, 9900, 558019480, 243282053, 243435, 10000, 1};
    source.distance_m = 8;
    source.distance_ms = 9900;
    source.maneuver.icon = ICON_TURN;
    source.maneuver.exit_angle = 45;
    source.maneuver.junction_angle_count = 1;
    source.maneuver.junction_angles[0] = 0;
    cr_stock_psf_area_t area = {0};
    assert(cr_stock_psf_query(reader, &source.fix, source.distance_m, &area));
    cr_map_guidance_t guidance = {
        .now_ms = 10000,
        .fix_ms = 9900,
        .distance_ms = 9900,
        .route_generation = source.route_generation,
        .maneuver_generation = source.maneuver_generation,
        .active = 1,
        .has_exit_angle = 1,
        .has_junction_angles = 1,
        .fix_valid = 1,
        .maneuver = source.maneuver,
        .course_deg = 243.435,
        .speed_m_s = 10,
        .distance_m = 8,
    };
    cr_map_match_trace_t trace;
    cr_map_match_t match = cr_map_match_traced(&area.graph, &guidance, &trace);
    assert(match.reason == CR_MAP_MATCHED && match.node_id == 0x90bb13 &&
           match.incoming_edge_id == 0x90bb82 && match.outgoing_edge_id == 0x6092f83c);
    cr_stock_psf_lane_split_t split;
    assert(cr_stock_psf_lane_split(reader, &area, &match, &split));
    assert(split.edge_id[0] == 0x90bb9c && split.members[0] == 1 &&
           split.edge_id[1] == 0x6092f83c && split.members[1] == 2);
    cp_scene_decision_t scene = {0};
    assert(cr_stock_psf_scene_build(&area, &match, &source, &scene.map));
    cr_stock_psf_scene_lane_split(&scene.map, &split, &trace, &source);
    assert(scene.map.lane_fallback.count == 2);
    scene.route = source.route_generation;
    scene.maneuver = source.maneuver_generation;
    scene.active = 1;
    scene.lanes = scene.map.lane_fallback;
    cp_exit_lane_fan_t fan;
    assert(cp_guidance_resolve_fan(IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT, 1, 45, &scene.lanes, &fan));
    assert(fan.directions[0] == CP_EXIT_DIRECTION_STRAIGHT &&
           fan.directions[1] == CP_EXIT_SIDE_DIRECTION_LAST && fan.recommended == 2);
    scene.view = CP_VIEW_EXIT;
    scene.available_views = CP_VIEW_AVAILABLE(CP_VIEW_EXIT);
    scene.exit_direction = fan.selected;
    scene.exit_recommended = fan.recommended;
    memcpy(scene.exit_directions, fan.directions, sizeof(fan.directions));
    unsigned char wire[CP_SCENE_MAX_BYTES];
    cp_scene_decision_t rendered;
    size_t encoded = cp_scene_encode(&scene, wire, sizeof(wire));
    assert(encoded && cp_scene_decode(wire, encoded, &rendered));
    assert(rendered.view == CP_VIEW_EXIT && rendered.lanes.count == 2 &&
           rendered.exit_recommended == 2 && rendered.lanes.lanes[1].primary == 45);

    cr_stock_psf_lane_split_t reversed = split;
    reversed.members[0] = 2;
    reversed.members[1] = 1;
    cr_stock_psf_scene_lane_split(&scene.map, &reversed, &trace, &source);
    assert(!scene.map.lane_fallback.count);
    source.maneuver_generation++;
    cr_stock_psf_scene_lane_split(&scene.map, &split, &trace, &source);
    assert(!scene.map.lane_fallback.count);

    size_t i = 0;
    while (i < area.graph.count && area.edges[i].id != match.incoming_edge_id) {
        ++i;
    }
    assert(i != area.graph.count && area.lane_numbers[i].connection[0]);
    const uint8_t expected[] = {0x83, 0x0d, 0, 0, 0, 3, 0, 2, 0, 0, 0, 0x20, 1};
    size_t at = area.lane_numbers[i].connection[0];
    assert(!memcmp(expected, reader->geometry + at, sizeof(expected)));
    psf_split_links_t links;
    for (size_t size = 0; size < sizeof(expected); ++size) {
        assert(!direct_split(reader, expected, size, 0, reader->attributes, reader->attribute_bytes,
                             match.node_id, &links));
    }
    uint8_t damaged[sizeof(expected)];
    memcpy(damaged, expected, sizeof(expected));
    damaged[11] = 0xf0; /* Implicit selector beyond the incident table. */
    assert(!direct_split(reader, damaged, sizeof(damaged), 0, reader->attributes,
                         reader->attribute_bytes, match.node_id, &links));
    damaged[11] = 0;
    assert(!direct_split(reader, damaged, sizeof(damaged), 0, reader->attributes,
                         reader->attribute_bytes, match.node_id, &links));
    match.outgoing_edge_id = 0x90bb11; /* A node ID cannot select a branch. */
    assert(!cr_stock_psf_lane_split(reader, &area, &match, &split));
    cr_stock_psf_area_free(&area);
}
static void check_forward(cr_stock_psf_t *reader) {
    struct cp_nav_fix fix = {1, 9900, 558018418, 243282232, 0, 0, 1};
    cr_stock_psf_area_t area = {0};
    assert(cr_stock_psf_query(reader, &fix, 30, &area));
    const cr_map_match_t matched = {
        .reason = CR_MAP_MATCHED,
        .node_id = 0x90bb12,
        .incoming_edge_id = 0x90bb9d,
        .outgoing_edge_id = 0x6092f82f,
    };
    cr_stock_psf_lane_split_t split;
    assert(cr_stock_psf_lane_split(reader, &area, &matched, &split));
    assert(split.edge_id[0] == 0x6092f82f && split.members[0] == 2 &&
           split.edge_id[1] == 0x90bb8b && split.members[1] == 1);
    cr_stock_psf_area_free(&area);
}
static cr_stock_exit_single_scene_t rendered_straight, rendered_exit;
static void check_exit_geometry(const cr_stock_kdk_t *doc, const cp_exit_lane_fan_t *fan,
                                cp_scene_decision_t *rendered, unsigned ramp) {
    cr_stock_exit_single_scene_t *scene = ramp ? &rendered_exit : &rendered_straight;
    assert(cr_stock_exit_psf_compile(doc, fan, &rendered->map, 328, 153, scene));
    assert(scene->count == 3 && scene->surface_count == 19);
    assert(scene->recommended_arrows == (ramp ? 2 : 1));
    const cr_stock_kdk_entry_t *recommended = cr_stock_kdk_find(doc, "RecommendedArrowFillColor");
    const uint32_t gray = 0x999999;
    assert(recommended && recommended->colors[0] != gray);
    assert(scene->arrows[0].color == (ramp ? gray : recommended->colors[0]));
    assert(scene->arrows[1].color == (ramp ? recommended->colors[0] : gray));
    assert(scene->arrows[2].color == gray);
    if (ramp) {
        assert(!memcmp(rendered_straight.surfaces, scene->surfaces,
                       scene->surface_count * sizeof(scene->surfaces[0])));
        assert(!memcmp(&rendered_straight.routes[2], &scene->routes[1], sizeof(scene->routes[1])));
        assert(!memcmp(&rendered_straight.routes[1], &scene->routes[2], sizeof(scene->routes[2])));
        /* A scene where the matched exit has been relabeled cannot send the
         * phone's recommendation down the other map branch. */
        rendered->map.exit = rendered->map.entrance;
        assert(!cr_stock_exit_psf_compile(doc, fan, &rendered->map, 328, 153, scene));
        assert(!scene->count && !scene->surface_count);
        assert(cr_stock_exit_fan_compile(doc, fan, 328, 153, scene));
        assert(memcmp(rendered_straight.surfaces, scene->surfaces,
                      scene->surface_count * sizeof(scene->surfaces[0])));
    }
}

/* Replay measured road geometry with a controlled iPhone fix and lane plan. */
static cr_map_match_t match_fork(const cr_stock_psf_area_t *area, const cr_nav_snapshot_t *source,
                                 cr_map_match_trace_t *trace) {
    cr_map_guidance_t guidance = {
        .now_ms = 10000,
        .fix_ms = source->fix.observed_ms,
        .distance_ms = source->distance_ms,
        .route_generation = source->route_generation,
        .maneuver_generation = source->maneuver_generation,
        .active = 1,
        .has_exit_angle = 1,
        .has_junction_angles = 1,
        .fix_valid = 1,
        .maneuver = source->maneuver,
        .course_deg = (double)source->fix.course_mdeg / CP_NAV_COURSE_SCALE,
        .speed_m_s = 10,
        .distance_m = source->distance_m,
    };
    return cr_map_match_traced(&area->graph, &guidance, trace);
}

static void transmit_exit(cp_scene_decision_t *scene, const cp_exit_lane_fan_t *fan,
                          cp_scene_decision_t *rendered) {
    scene->view = CP_VIEW_EXIT;
    scene->available_views = CP_VIEW_AVAILABLE(CP_VIEW_EXIT);
    scene->exit_direction = fan->selected;
    scene->exit_recommended = fan->recommended;
    memcpy(scene->exit_directions, fan->directions, sizeof(fan->directions));
    memcpy(scene->exit_secondary, fan->secondary, sizeof(fan->secondary));
    unsigned char wire[CP_SCENE_MAX_BYTES];
    size_t encoded = cp_scene_encode(scene, wire, sizeof(wire));
    assert(encoded && cp_scene_decode(wire, encoded, rendered));
    assert(rendered->view == CP_VIEW_EXIT && rendered->lanes.count == fan->count &&
           rendered->exit_direction == fan->selected &&
           rendered->exit_recommended == fan->recommended &&
           !memcmp(rendered->exit_directions, fan->directions, sizeof(fan->directions)) &&
           !memcmp(rendered->exit_secondary, fan->secondary, sizeof(fan->secondary)));
}

static void check_shared(cr_stock_psf_t *reader, const cr_stock_kdk_t *doc) {
    static const struct {
        int32_t latitude, longitude, course;
        int distance;
        uint32_t node, entry, straight, ramp;
    } cases[] = {
        {552213669, 254391642, 198435, 10, 0x90b96e, 0x90b9cd, 0x90b9cc, 0x40918eed},
        {552204589, 254386786, 15255, 18, 0x90b96b, 0x90b9bf, 0x90b9be, 0x40918ee2},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        struct cp_nav_fix fix = {
            1, 9900, cases[i].latitude, cases[i].longitude, cases[i].course, 10000, 1};
        cr_stock_psf_area_t area = {0};
        assert(cr_stock_psf_query(reader, &fix, cases[i].distance, &area));
        for (unsigned ramp = 0; ramp <= 1; ++ramp) {
            cr_nav_snapshot_t source = {
                .route_generation = 7,
                .maneuver_generation = 8 + ramp,
                .flags = CR_NAV_ACTIVE | CR_NAV_HAS_EXIT | CR_NAV_HAS_SIDES,
                .fix = fix,
                .distance_ms = 9900,
                .distance_m = cases[i].distance,
                .maneuver = {.icon = ramp ? ICON_TURN : ICON_APPROACH,
                             .exit_angle = ramp ? 45 : 0,
                             .junction_angle_count = 1,
                             .junction_angles = {ramp ? 0 : 45}},
            };
            cr_map_match_trace_t trace;
            cr_map_match_t match = match_fork(&area, &source, &trace);
            assert(match.reason == CR_MAP_MATCHED && match.node_id == cases[i].node &&
                   match.incoming_edge_id == cases[i].entry &&
                   match.outgoing_edge_id == (ramp ? cases[i].ramp : cases[i].straight));
            cr_stock_psf_lane_split_t split;
            assert(cr_stock_psf_lane_split(reader, &area, &match, &split));
            unsigned straight = split.edge_id[0] != cases[i].straight;
            assert(split.edge_id[straight] == cases[i].straight && split.members[straight] == 3 &&
                   split.edge_id[!straight] == cases[i].ramp && split.members[!straight] == 2);

            cp_scene_decision_t scene = {0};
            assert(cr_stock_psf_scene_build(&area, &match, &source, &scene.map));
            cr_stock_psf_scene_lane_split(&scene.map, &split, &trace, &source);
            scene.route = source.route_generation;
            scene.maneuver = source.maneuver_generation;
            scene.active = 1;
            scene.lanes = scene.map.lane_fallback;
            unsigned type = ramp ? IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT : IAP2_RGD_MT_FOLLOW_ROAD;
            cp_exit_lane_fan_t fan;
            assert(cp_guidance_resolve_fan(type, 1, (int)source.maneuver.exit_angle, &scene.lanes,
                                           &fan));
            assert(fan.directions[0] == CP_EXIT_DIRECTION_STRAIGHT &&
                   fan.directions[1] ==
                       (ramp ? CP_EXIT_SIDE_DIRECTION_LAST : CP_EXIT_DIRECTION_STRAIGHT) &&
                   fan.secondary[1] ==
                       (ramp ? CP_EXIT_DIRECTION_STRAIGHT : CP_EXIT_SIDE_DIRECTION_LAST) &&
                   fan.recommended == (ramp ? 2 : 3));
            /* A complete phone plan can recommend a single through lane,
             * even when both PSF lanes are connected to the straight branch. */
            if (doc) {
                memset(&scene.lanes, 0, sizeof(scene.lanes));
                scene.lanes.event_index = 50;
                scene.lanes.count = 2;
                scene.lanes.complete = scene.lanes.showing = 1;
                scene.lanes.lanes[0] =
                    (cr_lane_record_t){.position = 0,
                                       .status = ramp ? CR_LANE_POSSIBLE : CR_LANE_RECOMMENDED,
                                       .primary = 0,
                                       .angle_count = 1,
                                       .angles = {0}};
                scene.lanes.lanes[1] =
                    (cr_lane_record_t){.position = 1,
                                       .status = ramp ? CR_LANE_RECOMMENDED : CR_LANE_POSSIBLE,
                                       .primary = ramp ? 45 : 0,
                                       .angle_count = 2,
                                       .angles = {0, 45}};
                unsigned phone_type = ramp ? type : IAP2_RGD_MT_STRAIGHT_AHEAD;
                assert(cp_guidance_resolve_fan(phone_type, 1, (int)source.maneuver.exit_angle,
                                               &scene.lanes, &fan));
                assert(fan.recommended == (ramp ? 2 : 1));
            }
            cp_scene_decision_t rendered;
            transmit_exit(&scene, &fan, &rendered);
            if (doc) {
                check_exit_geometry(doc, &fan, &rendered, ramp);
            }

            size_t j = 0;
            while (j < area.graph.count && area.edges[j].id != cases[i].straight) {
                ++j;
            }
            assert(j < area.graph.count);
            int end = area.edges[j].nodes[1] == match.node_id;
            uint32_t at = area.lane_numbers[j].connection[end];
            assert(at);
            const unsigned swapped[] = {end ? 3 : 0, end ? 2 : 1};
            assert(!shared_destinations(reader, cases[i].straight, at, end, 3, swapped, 2));
            area.lane_numbers[j].connection[end] = 0;
            assert(!cr_stock_psf_lane_split(reader, &area, &match, &split));
            area.lane_numbers[j].connection[end] = at;
        }
        cr_stock_psf_area_free(&area);
    }
}
static void check_dedicated_three(cr_stock_psf_t *reader, const cr_stock_kdk_t *doc) {
    static const struct {
        int32_t latitude, longitude, course;
        int distance, side;
        uint32_t node, entry, straight, ramp;
    } cases[] = {
        {546662116, 252513025, 105945, 14, 45, 0x90b523, 0x90b587, 0x90b589, 0x6092c5a7},
        {568945636, 240759381, 6340, 14, -45, 0x90943d, 0x9094e6, 0x9094e5, 0x609185ae},
        {547228859, 252080890, 356186, 14, 22, 0x4091728b, 0x40917237, 0x4091723b, 0x6092ca93},
        {547130179, 252668523, 92603, 14, -22, 0x40917746, 0x409177ed, 0x409177f4, 0x409177f2},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        struct cp_nav_fix fix = {
            1, 9900, cases[i].latitude, cases[i].longitude, cases[i].course, 10000, 1};
        cr_stock_psf_area_t area = {0};
        assert(cr_stock_psf_query(reader, &fix, cases[i].distance, &area));
        const int angle = cases[i].side;
        const unsigned exit_lane = angle < 0 ? 0 : 2;
        for (unsigned ramp = 0; ramp <= 1; ++ramp) {
            cr_nav_snapshot_t source = {
                .route_generation = 7,
                .maneuver_generation = 8 + ramp,
                .flags = CR_NAV_ACTIVE | CR_NAV_HAS_EXIT | CR_NAV_HAS_SIDES,
                .fix = fix,
                .distance_ms = 9900,
                .distance_m = cases[i].distance,
                .maneuver = {.icon = ramp ? ICON_TURN : ICON_APPROACH,
                             .exit_angle = ramp ? angle : 0,
                             .junction_angle_count = 1,
                             .junction_angles = {ramp ? 0 : angle}},
            };
            cr_map_match_t match = match_fork(&area, &source, NULL);
            assert(match.reason == CR_MAP_MATCHED && match.node_id == cases[i].node &&
                   match.incoming_edge_id == cases[i].entry &&
                   match.outgoing_edge_id == (ramp ? cases[i].ramp : cases[i].straight));

            cp_scene_decision_t scene = {
                .active = 1,
                .route = source.route_generation,
                .maneuver = source.maneuver_generation,
                .lanes = {.event_index = 50, .count = 3, .showing = 1, .complete = 1},
            };
            assert(cr_stock_psf_scene_build(&area, &match, &source, &scene.map));
            for (unsigned j = 0; j < scene.lanes.count; ++j) {
                unsigned uses_exit = j == exit_lane;
                int direction = uses_exit ? angle : 0;
                scene.lanes.lanes[j] = (cr_lane_record_t){
                    .position = j,
                    .status = uses_exit == ramp ? CR_LANE_RECOMMENDED : CR_LANE_POSSIBLE,
                    .primary = direction,
                    .angle_count = 1,
                    .angles = {direction},
                };
            }
            unsigned type = IAP2_RGD_MT_STRAIGHT_AHEAD;
            if (ramp) {
                type = angle < 0 ? IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT
                                 : IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT;
            }
            cp_exit_lane_fan_t fan;
            assert(cp_guidance_resolve_fan(type, 1, (int)source.maneuver.exit_angle, &scene.lanes,
                                           &fan));
            cp_scene_decision_t rendered;
            transmit_exit(&scene, &fan, &rendered);

            const unsigned exit_mask = 1u << exit_lane;
            const unsigned all_lanes = (1u << fan.count) - 1;
            const unsigned expected = ramp ? exit_mask : all_lanes ^ exit_mask;
            cr_stock_exit_single_scene_t *mesh = ramp ? &rendered_exit : &rendered_straight;
            assert(cr_stock_exit_psf_compile(doc, &fan, &rendered.map, 328, 153, mesh));
            assert(mesh->count == 3 && mesh->surface_count == 19);
            assert(mesh->recommended_arrows == expected);
            if (ramp) {
                assert(!memcmp(mesh->surfaces, rendered_straight.surfaces,
                               mesh->surface_count * sizeof(mesh->surfaces[0])));
                assert(!memcmp(mesh->routes, rendered_straight.routes,
                               mesh->count * sizeof(mesh->routes[0])));

                /* An incompatible width or an extra lane membership must not
                 * reuse the geometry. The phone diagram remains available. */
                unsigned width = rendered.map.roads[rendered.map.exit].lane_count;
                assert(width == 1);
                rendered.map.roads[rendered.map.exit].lane_count = 2;
                assert(!cr_stock_exit_psf_compile(doc, &fan, &rendered.map, 328, 153, mesh));
                assert(!mesh->count && !mesh->surface_count);
                rendered.map.roads[rendered.map.exit].lane_count = width;
                fan.secondary[1] = fan.selected;
                assert(!cr_stock_exit_psf_compile(doc, &fan, &rendered.map, 328, 153, mesh));
                assert(cr_stock_exit_fan_compile(doc, &fan, 328, 153, mesh));
            }
        }
        cr_stock_psf_area_free(&area);
    }
    puts("P470 ExitView: four dedicated 2+1 forks, both route choices and fallback passed");
}

int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    cr_stock_kdk_t *doc = NULL;
    if (argc == 3) {
        cr_stock_blob_t blob;
        assert(cr_stock_resource_read(argv[2], "exitviewconfig_210x153.evx", &blob));
        assert(cr_stock_kdk_parse(blob.data, blob.size, &doc));
        cr_stock_blob_free(&blob);
    }
    cr_stock_psf_t *reader = cr_stock_psf_open(argv[1]);
    assert(reader);
    check_p470(reader);
    check_forward(reader);
    check_shared(reader, doc);
    if (doc) {
        check_dedicated_three(reader, doc);
        cr_stock_kdk_free(doc);
        puts("P470 ExitView: stable PSF geometry, phone lane highlights and schematic fallback "
             "passed");
    }
    cr_stock_psf_close(reader);
    puts("P470 lane splits: dedicated/shared, both route choices, scene transport and refusal "
         "passed");
    return 0;
}
