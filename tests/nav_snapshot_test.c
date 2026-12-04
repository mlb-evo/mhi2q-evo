#include "../src/maneuver_render/nav_snapshot.h"
#include <assert.h>
#include <stdio.h>

static cr_cmd_t records[6];
static void feed(cr_nav_decoder_t *d) {
    cr_nav_clear(d);
    cr_nav_set_owner(d, records + 1);
    for (unsigned i = 2; i < 6; ++i) {
        assert(cr_nav_receive(d, records + i) == (i == 5));
    }
}
int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    assert(fread(records, sizeof(records), 1, file) == 1 && fgetc(file) == EOF);
    fclose(file);
    assert(sizeof(cr_cmd_t) == 48);
    cr_nav_decoder_t d = {0};
    feed(&d);
    const cr_nav_snapshot_t *s = cr_nav_current(&d, 10000);
    assert(s);
    assert(s->route_generation == UINT64_C(0x0102030405060708) &&
           s->maneuver_generation == UINT64_C(0x1112131415161718));
    assert(s->fix.valid && s->fix.source_epoch == 7 && s->fix.observed_ms == 9000 &&
           s->distance_ms == 9000 && s->distance_m == 40);
    assert(s->fix.latitude_e7 == 481173000 && s->fix.longitude_e7 == 115166667 &&
           s->fix.course_mdeg == 84400 && s->fix.speed_mm_s == 11524);
    assert(s->flags == 7 && s->maneuver.icon == 2 && s->maneuver.exit_angle == -90 &&
           s->maneuver.junction_angle_count == 1 && !s->maneuver.junction_angles[0]);
    assert(!cr_nav_current(&d, 11001) && !d.current.route_generation);
    feed(&d);
    assert(!cr_nav_current(&d, 8999));
    feed(&d);
    d.owner_maneuver++;
    assert(!cr_nav_current(&d, 10000));
    feed(&d);
    d.owner_route++;
    assert(!cr_nav_current(&d, 10000));
    feed(&d);
    cr_nav_clear(&d);
    assert(!cr_nav_current(&d, 10000));
    feed(&d);
    cr_nav_receive(&d, records + 2);
    assert(!cr_nav_current(&d, 10000)); /* fragmented replacement */
    feed(&d);
    cr_cmd_t bad = records[2];
    bad.flags = 1;
    cr_nav_receive(&d, &bad);
    assert(!cr_nav_current(&d, 10000));
    feed(&d);
    bad = records[3];
    bad.payload[0] ^= 1;
    cr_nav_receive(&d, &bad);
    assert(!cr_nav_current(&d, 10000));
    cr_nav_clear(&d);
    cr_nav_set_owner(&d, records + 1);
    cr_nav_receive(&d, records + 2);
    cr_nav_receive(&d, records + 3);
    cr_nav_receive(&d, records + 3);
    cr_nav_receive(&d, records + 4);
    cr_nav_receive(&d, records + 5);
    assert(!cr_nav_current(&d, 10000));
    feed(&d);
    bad = records[1];
    bad.flags &= ~CR_NAV_OWNER_FLAG;
    cr_nav_clear(&d);
    cr_nav_set_owner(&d, &bad);
    for (unsigned i = 2; i < 6; ++i) {
        cr_nav_receive(&d, records + i);
    }
    assert(!cr_nav_current(&d, 10000));
    return 0;
}
