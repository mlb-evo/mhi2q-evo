/* CarPlay lane panel -> stock junction lane data -> stock identifiers. Host
 * check of the adapter policy; the identifier stages themselves are checked
 * against native emulation by exit_identifier_fixture_test.py. */
#include "../src/common/navigation/exit_identifier.h"
#include "../src/common/navigation/exit_junction.h"
#include <stdio.h>
#include <string.h>

static int failures;
static void expect(int condition, const char *what) {
    if (!condition) {
        printf("FAIL %s\n", what);
        ++failures;
    }
}
static cr_lane_record_t lane(uint16_t position, uint8_t status, int16_t primary, int16_t second) {
    cr_lane_record_t l = {position, status, 0, primary, {0}};
    if (second != primary) {
        l.angle_count = 2;
        l.angles[0] = primary;
        l.angles[1] = second;
    }
    return l;
}
static void check(const char *name, const cr_lane_record_t *lanes, unsigned count, int route,
                  const char *general, const char *reduced) {
    static cp_exit_identifiers_t ids;
    static cp_exit_model_t m;
    cr_lane_guidance_t g = {0, (uint8_t)count, 1, 1, {{0}}};
    cp_exit_junction_t j;
    memcpy(g.lanes, lanes, count * sizeof(*lanes));
    expect(cp_exit_junction_from_lanes(&g, route, &j), name);
    expect(cp_exit_identifiers_build(&j, &ids) == CP_EXIT_IDENTIFIER_BUILT, name);
    if (strcmp(ids.general, general) || strcmp(ids.reduced, reduced)) {
        printf("FAIL %s: %s %s\n", name, ids.general, ids.reduced);
        ++failures;
    }
    expect(cp_exit_model_parse(&m, ids.general) == CP_EXIT_MODEL_OK, name);
    expect(cp_exit_model_parse(&m, ids.reduced) == CP_EXIT_MODEL_OK, name);
}

int main(void) {
    /* Navigation core sectors: straight 8, left below, right above. */
    static const int angles[] = {-179, -135, -90, -45, -23, -22, 0, 22, 23, 45, 90, 135, 179, 180};
    static const unsigned sectors[] = {0, 2, 4, 6, 7, 7, 8, 9, 9, 10, 12, 14, 0, 0};
    for (unsigned i = 0; i < sizeof(angles) / sizeof(angles[0]); ++i) {
        expect(cp_exit_direction_of_angle(angles[i]) == sectors[i], "direction sector");
    }
    /* Positions count from the left; native lane 0 is the rightmost. */
    const cr_lane_record_t shared[] = {lane(0, CR_LANE_POSSIBLE, 0, 0),
                                       lane(1, CR_LANE_POSSIBLE, 0, 0),
                                       lane(2, CR_LANE_RECOMMENDED, 0, 45)};
    check("right exit from a shared lane", shared, 3, 45, "80-0903-0800-1810-2820",
          "80-0901-0800-1810-2820");
    const cr_lane_record_t keep[] = {
        lane(3, CR_LANE_RECOMMENDED, 23, 23), lane(2, CR_LANE_RECOMMENDED, 23, 23),
        lane(1, CR_LANE_POSSIBLE, 0, 0), lane(0, CR_LANE_POSSIBLE, 0, 0)};
    check("keep right, unordered panel", keep, 4, 23, "80-0903-1913-2800-3810",
          "80-0901-1911-2800-3810");
    const cr_lane_record_t left[] = {lane(0, CR_LANE_RECOMMENDED, -45, -45),
                                     lane(1, CR_LANE_POSSIBLE, 0, 0),
                                     lane(2, CR_LANE_POSSIBLE, 0, 0)};
    check("left exit", left, 3, -45, "80-0800-1810-2703", "80-0800-1810-2701");

    cp_exit_junction_t j;
    cr_lane_guidance_t g = {
        0, 2, 1, 1, {lane(0, CR_LANE_POSSIBLE, 0, 0), lane(2, CR_LANE_POSSIBLE, 0, 0)}};
    expect(!cp_exit_junction_from_lanes(&g, 0, &j), "position gap refused");
    g.lanes[1].position = 1;
    expect(!cp_exit_junction_from_lanes(&g, 180, &j), "route outside the angle range refused");
    g.complete = 0;
    expect(!cp_exit_junction_from_lanes(&g, 0, &j), "incomplete panel refused");
    g.complete = 1;
    g.lanes[1].status = 0;
    expect(!cp_exit_junction_from_lanes(&g, 0, &j), "unknown lane status refused");
    if (!failures) {
        printf("exit junction adapter OK\n");
    }
    return failures != 0;
}
