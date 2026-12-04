#include "../src/carplay_manager/vehicle_measurements.h"
#include <assert.h>
#include <math.h>
#include <string.h>

int main(void) {
    struct cm_vehicle_raw_measurements raw;
    struct cm_vehicle_measurements m;
    memset(&raw, 0, sizeof(raw));
    raw.generation = 1;
    const struct cm_vehicle_bc_value metric = {1, 1, 1, 0, 100, 1234};
    raw.total_range = raw.range_1 = raw.temperature = raw.real_speed = raw.display_speed = metric;
    raw.total_range.value = 400;
    raw.range_1.value = 300;
    raw.temperature.value = -0.6;
    raw.real_speed.value = 36;
    raw.display_speed.value = 72;
    raw.speed_validity = raw.tank_present = raw.tank_validity = 1;
    raw.fuel_warning = raw.reverse = raw.reverse_validity = 1;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(m.generation == 1 && m.status.valid == 7 && m.status.range_km == 400);
    assert(m.status.temperature_deci_c == -6 && m.status.range_warning == 1);
    assert(m.speed_valid && m.speed_mm_s == 10000 && m.speed_observed_ms == 1234);
    assert(m.reverse_valid && m.reverse);
    /* Independent expected status payload: 400 km, -1 C, warning true. */
    const unsigned char expected[] = {0x40, 0x40, 0, 23, 0xa1, 1,    0, 6, 0, 3, 1, 0x90,
                                      0,    6,    0, 4,  0xff, 0xff, 0, 5, 0, 6, 1};
    unsigned char wire[64];
    assert(iap2_vehicle_encode_status(&m.status, 7, wire, sizeof(wire)) == sizeof(expected));
    assert(!memcmp(wire, expected, sizeof(expected)));
    raw.total_range.state = 0;
    raw.range_1.unit = 1;
    raw.range_1.value = 100;
    raw.temperature.unit = 1;
    raw.temperature.value = 32;
    raw.temperature.state = 0; /* Must NOT suppress an otherwise valid temperature. */
    raw.real_speed.state = 0;
    raw.display_speed.unit = 1;
    raw.display_speed.value = 60;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(m.status.range_km == 161 && m.status.temperature_deci_c == 0);
    assert(m.speed_mm_s == 26820);
    raw.temperature.unit = 0;
    raw.temperature.value = -0.65;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(m.status.temperature_deci_c == -6); /* Java rounding, then wire rounding. */
    raw.temperature.value = -0.66;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(m.status.temperature_deci_c == -7);
    /* An invalid callback revokes the old sample immediately. */
    raw.speed_validity = raw.tank_validity = raw.reverse_validity = 0;
    raw.standstill_validity = raw.standstill = 1;
    raw.range_1.validity = 0;
    raw.temperature.validity = 0;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(!m.speed_valid && !m.status.valid && !m.reverse_valid);
    assert(m.standstill_valid && m.standstill);
    raw.display_speed.unit = 99;
    raw.speed_validity = 1;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(!m.speed_valid);
    raw.real_speed = metric;
    raw.real_speed.value = INFINITY;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(!m.speed_valid);
    raw.real_speed.value = NAN;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(!m.speed_valid);
    raw.generation = 0;
    cm_vehicle_measurements_normalize(&raw, &m);
    assert(!m.generation && !m.status.valid && !m.standstill_valid);
    unsigned engine = 99;
    assert(cm_vehicle_engine_type(1, 1, 6, &engine) && engine == 1);
    assert(cm_vehicle_engine_type(1, 1, 7, &engine) && engine == 0);
    assert(cm_vehicle_engine_type(1, 1, 3, &engine) && engine == 2);
    assert(cm_vehicle_engine_type(1, 1, 8, &engine) && engine == 3);
    for (int value = 0; value < 12; ++value) {
        if (value == 3 || value == 6 || value == 7 || value == 8) {
            continue;
        }
        engine = 99;
        assert(!cm_vehicle_engine_type(1, 1, value, &engine) && engine == 99);
    }
    assert(!cm_vehicle_engine_type(0, 1, 6, &engine));
    assert(!cm_vehicle_engine_type(1, 0, 6, &engine));
    return 0;
}
