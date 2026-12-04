#include "../src/carplay_manager/vehicle_session.h"
#include <assert.h>
#include <string.h>

struct sink {
    unsigned calls, admitted;
    int result;
    size_t size;
    unsigned char frame[1024];
};
static int emit(void *context, const unsigned char *p, size_t n) {
    struct sink *s = context;
    ++s->calls;
    if (s->result > 0) {
        assert(n <= sizeof(s->frame));
        memcpy(s->frame, p, n);
        s->size = n;
        ++s->admitted;
    }
    return s->result;
}
static void status_lifecycle(void) {
    struct cm_vehicle_session s;
    struct cm_vehicle_measurements m;
    struct sink out;
    memset(&m, 0, sizeof(m));
    memset(&out, 0, sizeof(out));
    m.generation = 1;
    m.status.valid = 3;
    m.status.range_km = 400;
    m.status.temperature_deci_c = -6;
    out.result = 1;
    cm_vehicle_session_begin(&s, 10, 3, 7, 0);
    assert(!cm_vehicle_session_tick(&s, 10, &m, 0, emit, &out) && !out.calls);
    const unsigned char request[] = {0, 4, 0, 3, 0, 4, 0, 4, 0, 4, 0, 6};
    assert(cm_vehicle_session_receive(&s, 0xa100, request, sizeof(request)) == 1);
    assert(s.status_requested == 3); /* Unadvertised warning is never sent. */
    assert(cm_vehicle_session_tick(&s, 10, &m, 200, emit, &out) == 1);
    assert(out.admitted == 1 && out.size == 18 && out.frame[4] == 0xa1);
    assert(cm_vehicle_session_receive(&s, 0xa100, request, sizeof(request)) == 1);
    assert(!cm_vehicle_session_tick(&s, 10, &m, 220, emit, &out));
    m.status.range_km = 399;
    ++m.generation; /* An unrelated source reconnect must preserve the 1 Hz budget. */
    assert(!cm_vehicle_session_tick(&s, 10, &m, 400, emit, &out));
    m.status.range_km = 398;
    /* No further source callback: deadline still sends the final value. */
    assert(cm_vehicle_session_tick(&s, 10, &m, 1200, emit, &out) == 1);
    assert(out.admitted == 2 && out.frame[10] == 1 && out.frame[11] == 0x8e);
    m.status.temperature_deci_c = -9; /* Same rounded wire value. */
    assert(!cm_vehicle_session_tick(&s, 10, &m, 2200, emit, &out));
    m.status.range_km = 300;
    out.result = 0;
    assert(!cm_vehicle_session_tick(&s, 10, &m, 2400, emit, &out));
    assert(out.admitted == 2);
    out.result = 1;
    m.status.range_km = 299;
    assert(!cm_vehicle_session_tick(&s, 10, &m, 2500, emit, &out));
    assert(cm_vehicle_session_tick(&s, 10, &m, 2600, emit, &out) == 1);
    assert(out.frame[10] == 1 && out.frame[11] == 0x2b);
    assert(!cm_vehicle_session_tick(&s, 9, &m, 3700, emit, &out));
    assert(cm_vehicle_session_receive(&s, 0xa102, NULL, 0) == 1);
    m.status.range_km = 200;
    assert(!cm_vehicle_session_tick(&s, 10, &m, 3800, emit, &out));
    assert(cm_vehicle_session_receive(&s, 0xa100, request, sizeof(request)) == 1);
    assert(cm_vehicle_session_tick(&s, 10, &m, 3801, emit, &out) == 1);
    const unsigned char malformed[] = {0, 4, 0, 3, 0};
    assert(cm_vehicle_session_receive(&s, 0xa100, malformed, sizeof(malformed)) == -1);
    assert(!s.status_requested);
    assert(cm_vehicle_session_receive(&s, 0xa100, request, sizeof(request)) == 1);
    m.generation = 0;
    assert(!cm_vehicle_session_tick(&s, 10, &m, 4000, emit, &out));
    m.generation = 2;
    m.status.valid = 0;
    assert(!cm_vehicle_session_tick(&s, 10, &m, 4200, emit, &out));
    m.status.valid = 1;
    assert(!cm_vehicle_session_tick(&s, 10, &m, 4400, emit, &out));
    assert(cm_vehicle_session_tick(&s, 10, &m, 4801, emit, &out) == 1);
    assert(cm_vehicle_session_tick(&s, 10, &m, 4800, emit, &out) == -1 && !s.epoch);
    cm_vehicle_session_begin(&s, 11, 3, 7, 5000);
    assert(!cm_vehicle_session_tick(&s, 11, &m, 5000, emit, &out));
    cm_vehicle_session_reset(&s);
    assert(!s.epoch && !s.status_requested);
}
static void speed_lifecycle(void) {
    struct cm_vehicle_session s;
    struct cm_vehicle_measurements m;
    struct sink out;
    memset(&m, 0, sizeof(m));
    memset(&out, 0, sizeof(out));
    m.generation = 1;
    m.speed_valid = 1;
    m.speed_mm_s = 12000;
    out.result = 1;
    cm_vehicle_session_begin(&s, 1, 3, 7, 0);
    const unsigned char speed[] = {0, 4, 0, 4};
    assert(cm_vehicle_session_receive(&s, 0xfffa, speed, sizeof(speed)) == 1);
    for (unsigned now = 0; now <= 1000; now += 200) {
        m.speed_observed_ms = now;
        m.reverse_valid = 1;
        m.reverse = now == 400;
        assert(cm_vehicle_session_tick(&s, 1, &m, now, emit, &out) == (now == 1000));
    }
    assert(out.admitted == 1 && out.frame[4] == 0xff && out.frame[5] == 0xfb);
    assert(strstr((const char *)out.frame + 10, ",C,R,0,6,"));
    m.speed_valid = 0; /* Explicit invalidation immediately clears buffered samples. */
    assert(!cm_vehicle_session_tick(&s, 1, &m, 1200, emit, &out) && !s.sample_count);
    assert(!cm_vehicle_session_tick(&s, 1, &m, 2200, emit, &out) && out.admitted == 1);
    m.standstill_valid = m.standstill = 1;
    m.reverse = 0;
    assert(cm_vehicle_session_tick(&s, 1, &m, 2400, emit, &out) == 1);
    assert(strstr((const char *)out.frame + 10, ",C,U,0,1,0.00,0.000*"));
    m.standstill_valid = 0;
    assert(!cm_vehicle_session_tick(&s, 1, &m, 2600, emit, &out));
    m.speed_valid = 1;
    m.speed_observed_ms = 4000; /* Future samples never pass freshness. */
    assert(!cm_vehicle_session_tick(&s, 1, &m, 2800, emit, &out));
    m.speed_observed_ms = 2800;
    assert(!cm_vehicle_session_tick(&s, 1, &m, 3900, emit, &out));
    assert(cm_vehicle_session_receive(&s, 0xfffc, NULL, 0) == 1);
    m.speed_observed_ms = 4000;
    assert(!cm_vehicle_session_tick(&s, 1, &m, 4000, emit, &out) && !s.sample_count);
}
static void speed_batch_keeps_fresh_samples(void) {
    struct cm_vehicle_session s;
    struct cm_vehicle_measurements m = {0};
    struct sink out = {0};
    const unsigned char speed[] = {0, 4, 0, 4};
    m.generation = m.speed_valid = 1;
    m.speed_mm_s = 12000;
    out.result = 1;
    cm_vehicle_session_begin(&s, 1, 0, IAP2_LOCATION_SPEED, 0);
    assert(cm_vehicle_session_receive(&s, 0xfffa, speed, sizeof(speed)) == 1);
    for (unsigned now = 0; now < 1000; now += 200) {
        m.speed_observed_ms = now;
        assert(!cm_vehicle_session_tick(&s, 1, &m, now, emit, &out));
    }
    m.speed_observed_ms = 1020;
    assert(cm_vehicle_session_tick(&s, 1, &m, 1020, emit, &out) == 1);
    assert(strstr((const char *)out.frame + 10, "$PASCD,0.200,C,U,0,5,"));
}
static void nmea_lifecycle(void) {
    struct cm_vehicle_session s;
    struct cm_vehicle_measurements m;
    struct sink out;
    memset(&m, 0, sizeof(m));
    memset(&out, 0, sizeof(out));
    out.result = 1;
    m.generation = 1;
    const char gga[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
    memcpy(m.gga.sentence, gga, sizeof(gga));
    m.gga.size = sizeof(gga) - 1;
    m.gga.revision = 1;
    cm_vehicle_session_begin(&s, 5, 3, 7, 0);
    const unsigned char request[] = {0, 4, 0, 1};
    assert(cm_vehicle_session_receive(&s, 0xfffa, request, sizeof(request)) == 1);
    out.result = 0;
    assert(!cm_vehicle_session_tick(&s, 5, &m, 0, emit, &out) && !s.gga_sent);
    out.result = 1;
    assert(cm_vehicle_session_tick(&s, 5, &m, 200, emit, &out) == 1 && s.gga_sent == 1);
    assert(!cm_vehicle_session_tick(&s, 5, &m, 400, emit, &out) && out.admitted == 1);
    m.gga.revision = 2;
    assert(!cm_vehicle_session_tick(&s, 5, &m, 2200, emit, &out));
    m.gga.observed_ms = 2300;
    m.gga.sentence[7] ^= 1;
    assert(!cm_vehicle_session_tick(&s, 5, &m, 2400, emit, &out));
    m.gga.sentence[7] ^= 1;
    assert(cm_vehicle_session_tick(&s, 5, &m, 2600, emit, &out) == 1);
    cm_vehicle_session_reset(&s);
    assert(!cm_vehicle_session_tick(&s, 5, &m, 2800, emit, &out));
}
int main(void) {
    status_lifecycle();
    speed_lifecycle();
    speed_batch_keeps_fresh_samples();
    nmea_lifecycle();
    return 0;
}
