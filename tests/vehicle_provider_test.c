#include "../src/carplay_manager/vehicle_provider.h"
#include <assert.h>
#include <string.h>
int main(void) {
    struct cm_vehicle_provider p;
    struct cm_vehicle_measurements m;
    struct cm_vehicle_identity identity;
    memset(&p, 0, sizeof(p));
    uint64_t kombi = cm_vehicle_provider_bind(&p, CM_VEHICLE_SOURCE_KOMBI);
    uint64_t location = cm_vehicle_provider_bind(&p, CM_VEHICLE_SOURCE_LOCATION);
    assert(kombi && location && kombi != location);
    p.raw.total_range = (struct cm_vehicle_bc_value){1, 1, 1, 0, 450, 100};
    p.identity.engine_valid = 1;
    p.identity.engine = 1;
    const char gga[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
    char borrowed[sizeof(gga)];
    memcpy(borrowed, gga, sizeof(gga));
    assert(cm_vehicle_provider_nmea(&p, location, borrowed, sizeof(gga) - 1, 100));
    memset(borrowed, 'x', sizeof(borrowed));
    cm_vehicle_provider_snapshot(&p, &m, &identity);
    assert(m.status.range_km == 450 && !strcmp(m.gga.sentence, gga));
    assert(identity.engine_valid && identity.engine == 1 && m.gga.revision == 1);
    cm_vehicle_provider_retire(&p, CM_VEHICLE_SOURCE_LOCATION, location);
    assert(!cm_vehicle_provider_accept(&p, CM_VEHICLE_SOURCE_LOCATION, location));
    uint64_t next = cm_vehicle_provider_bind(&p, CM_VEHICLE_SOURCE_LOCATION);
    assert(next && next != location);
    assert(!cm_vehicle_provider_nmea(&p, location, gga, sizeof(gga) - 1, 200));
    cm_vehicle_provider_snapshot(&p, &m, &identity);
    assert(!m.gga.revision && m.status.range_km == 450 && identity.engine_valid);
    assert(cm_vehicle_provider_nmea(&p, next, gga, sizeof(gga) - 1, 300));
    cm_vehicle_provider_retire(&p, CM_VEHICLE_SOURCE_LOCATION, location); /* Late teardown. */
    cm_vehicle_provider_snapshot(&p, &m, &identity);
    assert(m.gga.revision == 2);
    cm_vehicle_provider_retire(&p, CM_VEHICLE_SOURCE_KOMBI, kombi);
    cm_vehicle_provider_snapshot(&p, &m, &identity);
    assert(!m.status.valid && !identity.engine_valid && m.gga.revision == 2);
    p.raw.generation = UINT64_MAX - 1;
    assert(!cm_vehicle_provider_bind(&p, CM_VEHICLE_SOURCE_LOCATION));
    assert(p.epochs[CM_VEHICLE_SOURCE_LOCATION] == next);
    return 0;
}
