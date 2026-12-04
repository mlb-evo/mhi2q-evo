#include "../src/maneuver_render/map_diagnostics.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    cr_nav_decoder_t d = {0};
    cr_nav_snapshot_t *s = &d.current;
    d.owner_route = s->route_generation = 1;
    d.owner_maneuver = s->maneuver_generation = 2;
    s->flags = CR_NAV_FLAGS_ALL;
    s->fix.valid = 1;
    s->fix.source_epoch = 1;
    s->fix.observed_ms = s->distance_ms = 10000;
    s->distance_m = 25;
    s->maneuver.icon = ICON_TURN;
    s->maneuver.exit_angle = 90;
    s->maneuver.junction_angle_count = 1;
    unsigned good = cr_map_diagnostic_status(&d, 10000);
    /* Captured phone input: explicit unknown angle and absent side list. */
    s->maneuver.exit_angle = 1000;
    s->flags &= ~CR_NAV_HAS_SIDES;
    assert(!strcmp(cr_map_diagnostic_exit(s), "unknown"));
    assert(!strcmp(cr_map_diagnostic_sides(s), "missing"));
    assert(cr_map_diagnostic_status(&d, 10000) != good);
    s->maneuver.exit_angle = 90;
    s->flags = CR_NAV_FLAGS_ALL;
    assert(cr_map_diagnostic_status(&d, 10000) == good);
    assert(cr_map_diagnostic_status(&d, 12000) == good);
    assert(cr_map_diagnostic_status(&d, 12001) != good);
    assert(!strcmp(cr_map_diagnostic_time(0, 10000), "missing"));
    assert(!strcmp(cr_map_diagnostic_time(10001, 10000), "future"));
    s->fix.valid = 0;
    assert(cr_map_diagnostic_status(&d, 10000) != good);
    s->fix.valid = 1;
    d.owner_maneuver++;
    assert(cr_map_diagnostic_status(&d, 10000) != good);
    d.owner_maneuver--;
    s->distance_m = CR_MAP_MAX_LOOKAHEAD_M + 1;
    assert(cr_map_diagnostic_status(&d, 10000) != good);
    s->distance_m = 25;
    s->maneuver.junction_angles[0] = NAN;
    assert(!strcmp(cr_map_diagnostic_sides(s), "unknown"));
    assert(cr_map_diagnostic_status(&d, 10000) != good);
    s->maneuver.junction_angle_count = MAX_JUNCTION_ANGLES + 1;
    assert(!strcmp(cr_map_diagnostic_sides(s), "invalid"));
    cr_map_diagnostic_t log = {0};
    assert(cr_map_diagnostic_changed(&log, good, 10000));
    assert(!cr_map_diagnostic_changed(&log, good, 999999));
    assert(!cr_map_diagnostic_changed(&log, good + 1, 10001));
    assert(cr_map_diagnostic_changed(&log, good + 1, 15000));
    assert(!cr_map_diagnostic_changed(&log, good + 2, 15001));
    assert(cr_map_diagnostic_changed(&log, good + 2, 20000));
    assert(cr_map_diagnostic_changed(&log, good, 100));
    puts("map diagnostics: captured missing angles, freshness, ownership and throttling passed");
    return 0;
}
