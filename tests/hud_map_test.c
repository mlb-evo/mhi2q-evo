#include "../src/maneuver_render/hud_map.h"
#include <assert.h>
int main(void) {
    cr_nav_decoder_t d = {0};
    d.ready = 1;
    d.token = 0x01020304;
    d.owner_route = d.current.route_generation = UINT64_C(0x0102030405060708);
    d.owner_maneuver = d.current.maneuver_generation = UINT64_C(0x1112131415161718);
    d.current.flags = CR_NAV_FLAGS_ALL;
    d.current.distance_m = 30;
    d.current.distance_ms = 9100;
    d.current.fix = (struct cp_nav_fix){9, 9000, 0, 0, 0, 5000, 1};
    d.current.maneuver.icon = ICON_TURN;
    d.current.maneuver.junction_angle_count = 1;
    cr_stock_psf_scene_t map = {0};
    map.route_generation = d.owner_route;
    map.maneuver_generation = d.owner_maneuver;
    map.key = 1;
    map.icon = ICON_TURN;
    map.count = 3;
    map.entrance = 0;
    map.exit = 1;
    for (unsigned i = 0; i < 3; ++i) {
        map.roads[i].axis.count = 2;
    }
    map.roads[0].axis.points[1] = (cr_stock_kdk_point_t){0, -100, 0};
    map.roads[1].axis.points[1] = (cr_stock_kdk_point_t){100, 100, 0};
    map.roads[2].axis.points[1] = (cr_stock_kdk_point_t){-100, 0, 0};
    cr_cmd_t packet;
    cr_hud_map_packet(&d, &map, 9500, &packet);
    const uint8_t expected[48] = {0x84, 1,    1,    2,    3,    4,    1,    2,    3,    4,
                                  5,    6,    7,    8,    0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
                                  0x17, 0x18, 0x05, 0xdc, 1,    0,    0,    0x5a, 0xff, 0x4c};
    assert(sizeof(packet) == sizeof(expected) && !memcmp(&packet, expected, sizeof(expected)));
    map.evidence_ms = 8500;
    cr_hud_map_packet(&d, &map, 9500, &packet);
    assert(packet.payload[CR_HUD_MAP_LEASE_MS] == 0x03 &&
           packet.payload[CR_HUD_MAP_LEASE_MS + 1] == 0xe8);
    map.evidence_ms = 0;
    map.count = 5;
    map.roads[3] = map.roads[2];
    map.roads[4] = map.roads[2];
    d.current.flags = CR_NAV_ACTIVE | CR_NAV_HAS_EXIT;
    d.current.maneuver.junction_angle_count = 0;
    cr_hud_map_packet(&d, &map, 9500, &packet);
    assert(packet.flags == CR_HUD_MAP_VALID && packet.payload[CR_HUD_MAP_COUNT] == 3);
    map.count = 3;
    d.current.flags = CR_NAV_FLAGS_ALL;
    d.current.maneuver.junction_angle_count = 1;
    /* An old outgoing animation owner cannot enrich the active HUD owner. */
    ++map.maneuver_generation;
    cr_hud_map_packet(&d, &map, 9500, &packet);
    assert(!packet.flags);
    --map.maneuver_generation;
    cr_hud_map_packet(&d, NULL, 9500, &packet);
    assert(!packet.flags);
    cr_hud_map_packet(&d, &map, 11000, &packet);
    assert(!packet.flags);
    cr_hud_map_packet(&d, &map, 8999, &packet);
    assert(!packet.flags);
    map.roads[2].axis.points[1].x = NAN;
    cr_hud_map_packet(&d, &map, 9500, &packet);
    assert(!packet.flags);
    d.ready = 0;
    cr_hud_map_packet(&d, &map, 9500, &packet);
    assert(!packet.flags);
    cr_hud_map_packet(NULL, NULL, 9500, &packet);
    assert(packet.cmd == EVT_HUD_MAP && !packet.flags);
    return 0;
}
