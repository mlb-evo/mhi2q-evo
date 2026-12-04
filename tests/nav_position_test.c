#include "../src/carplay_manager/vehicle_provider.h"
#include "../src/common/carplay_nav_diagnostic.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct cm_vehicle_provider provider;
static uint64_t epoch;
static void sentence(const char *body, char *out) {
    unsigned checksum = 0;
    for (const char *p = body; *p; ++p) {
        checksum ^= (unsigned char)*p;
    }
    (void)snprintf(out, IAP2_VEHICLE_NMEA_MAX_BYTES + 1, "$%s*%02X", body, checksum);
}
static void receive(const char *body, unsigned valid) {
    char text[IAP2_VEHICLE_NMEA_MAX_BYTES + 1];
    sentence(body, text);
    assert(cm_vehicle_provider_nmea(&provider, epoch, text, strlen(text), 9000));
    struct cm_vehicle_measurements m;
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(m.fix.valid == valid);
    if (valid) {
        assert(m.fix.source_epoch == epoch && m.fix.observed_ms == 9000);
    } else {
        assert(!m.fix.source_epoch && !m.fix.observed_ms && !m.fix.latitude_e7 &&
               !m.fix.course_mdeg);
    }
}
int main(void) {
    struct cp_nav_diagnostic diagnostic = {0};
    assert(cp_nav_diagnostic_changed(&diagnostic, 1, 0));
    assert(!cp_nav_diagnostic_changed(&diagnostic, 1, 6000));
    assert(!cp_nav_diagnostic_changed(&diagnostic, 2, 4999));
    assert(cp_nav_diagnostic_changed(&diagnostic, 2, 5000));
    assert(!cp_nav_diagnostic_changed(&diagnostic, 3, 9999));
    assert(cp_nav_diagnostic_changed(&diagnostic, 3, 10000));
    assert(cp_nav_diagnostic_changed(&diagnostic, 4, 9000));
    assert(cp_nav_fix_diagnose(NULL, 10000) == CP_NAV_FIX_ABSENT);
    struct cp_nav_fix sample = {0};
    assert(cp_nav_fix_diagnose(&sample, 10000) == CP_NAV_FIX_INVALID);
    sample.valid = 1;
    assert(cp_nav_fix_diagnose(&sample, 10000) == CP_NAV_FIX_UNOWNED);
    sample.source_epoch = 1;
    sample.observed_ms = 10001;
    assert(cp_nav_fix_diagnose(&sample, 10000) == CP_NAV_FIX_FUTURE);
    sample.observed_ms = 8000;
    assert(cp_nav_fix_diagnose(&sample, 10000) == CP_NAV_FIX_FRESH);
    assert(cp_nav_fix_diagnose(&sample, 10001) == CP_NAV_FIX_STALE);
    assert(!strcmp(cp_nav_fix_diagnostic_name(CP_NAV_FIX_STALE), "stale"));
    epoch = cm_vehicle_provider_bind(&provider, CM_VEHICLE_SOURCE_LOCATION);
    assert(provider.rmc_status == CM_RMC_UNSEEN);
    const char literal[] = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A";
    assert(cm_vehicle_provider_nmea(&provider, epoch, literal, sizeof(literal) - 1, 9000));
    assert(provider.rmc_status == CM_RMC_VALID);
    struct cm_vehicle_measurements m;
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(m.fix.valid && m.fix.latitude_e7 == 481173000 && m.fix.longitude_e7 == 115166667);
    assert(m.fix.course_mdeg == 84400 && m.fix.speed_mm_s == 11524 && m.fix.observed_ms == 9000);
    char gga[IAP2_VEHICLE_NMEA_MAX_BYTES + 1];
    sentence("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,", gga);
    assert(cm_vehicle_provider_nmea(&provider, epoch, gga, strlen(gga), 9001));
    assert(provider.rmc_status == CM_RMC_VALID && provider.fix.observed_ms == 9000);
    receive("GPRMC,123519,A,4807.038,S,01131.000,W,022.4,084.4,230394,003.1,W", 1);
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(m.fix.latitude_e7 == -481173000 && m.fix.longitude_e7 == -115166667);
    /* Literal stock-format E vector: independently fixed checksum, unchanged
     * numeric meaning and acquisition time through the production parser. */
    const char estimated[] = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,,,E*78";
    assert(cm_vehicle_provider_nmea(&provider, epoch, estimated, sizeof(estimated) - 1, 9000));
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(m.fix.valid && m.fix.latitude_e7 == 481173000 && m.fix.longitude_e7 == 115166667 &&
           m.fix.course_mdeg == 84400 && m.fix.speed_mm_s == 11524 && m.fix.observed_ms == 9000);
    assert(provider.rmc_status == CM_RMC_VALID_ESTIMATED);
    assert(!strcmp(cm_vehicle_rmc_status_name(provider.rmc_status), "valid-estimated"));
    assert(cm_vehicle_provider_nmea(&provider, epoch, gga, strlen(gga), 9001));
    assert(provider.rmc_status == CM_RMC_VALID_ESTIMATED && provider.fix.observed_ms == 9000);
    receive("GPRMC,123519,V,4807.038,N,01131.000,E,22.4,84.4,230394,,,E", 0);
    assert(provider.rmc_status == CM_RMC_STATUS);
    receive("GPRMC,123519,A,4807.038,N,01131.000,E,22.4,,230394,,,E", 0);
    assert(provider.rmc_status == CM_RMC_COURSE);
    receive("GPRMC,123519,A,4860.0,N,01131.000,E,22.4,84.4,230394,,,E", 0);
    assert(provider.rmc_status == CM_RMC_COORDINATE);
    const char *bad[] = {"GPRMC,123519,V,4807.038,N,01131.000,E,022.4,084.4,230394,,",
                         "GPRMC,123519,A,4860.0,N,01131.000,E,022.4,084.4,230394,,",
                         "GPRMC,123519,A,9100.0,N,01131.000,E,022.4,084.4,230394,,",
                         "GPRMC,123519,A,4807.038,N,18100.0,E,022.4,084.4,230394,,",
                         "GPRMC,123519,A,4807.038,X,01131.000,E,022.4,084.4,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,,084.4,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,022.4,,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,-1,084.4,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,1001,084.4,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,1,360,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,1,nan,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,1,8e1,230394,,",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,1,84,230394,,,N",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,1,84,230394,,,M",
                         "GPRMC,123519,A,4807.038,N,01131.000,E,1,84,230394,,,S"};
    const enum cm_vehicle_rmc_status reasons[] = {
        CM_RMC_STATUS, CM_RMC_COORDINATE, CM_RMC_COORDINATE, CM_RMC_COORDINATE, CM_RMC_COORDINATE,
        CM_RMC_SPEED,  CM_RMC_COURSE,     CM_RMC_SPEED,      CM_RMC_SPEED,      CM_RMC_COURSE,
        CM_RMC_COURSE, CM_RMC_COURSE,     CM_RMC_MODE,       CM_RMC_MODE,       CM_RMC_MODE};
    assert(sizeof(reasons) / sizeof(reasons[0]) == sizeof(bad) / sizeof(bad[0]));
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        assert(cm_vehicle_provider_nmea(&provider, epoch, literal, sizeof(literal) - 1, 9000));
        receive(bad[i], 0);
        assert(provider.rmc_status == reasons[i]);
        assert(cm_vehicle_provider_nmea(&provider, epoch, gga, strlen(gga), 9001));
        assert(provider.rmc_status == reasons[i] && !provider.fix.valid);
    }
    receive("GPRMC,123519,A,0000.0,N,00000.0,E,0,0,230394,,,A", 1);
    receive("GPRMC,123519,A,9000.0,N,18000.0,E,0,359.99999,230394,,,D", 1);
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(m.fix.latitude_e7 == 900000000 && m.fix.longitude_e7 == 1800000000 &&
           !m.fix.course_mdeg);
    char broken[sizeof(literal)];
    memcpy(broken, literal, sizeof(literal));
    broken[sizeof(literal) - 2] = '0';
    assert(!cm_vehicle_provider_nmea(&provider, epoch, broken, sizeof(broken) - 1, 9001));
    assert(provider.rmc_status == CM_RMC_FRAMING);
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(!m.fix.valid);
    assert(cm_vehicle_provider_nmea(&provider, epoch, literal, sizeof(literal) - 1, 9002));
    assert(!cm_vehicle_provider_nmea(&provider, epoch, "$GPRMC", 6, 9002));
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(!m.fix.valid);
    assert(cm_vehicle_provider_nmea(&provider, epoch, literal, sizeof(literal) - 1, 9002));
    receive("GPRMC,123519,A", 0);
    assert(provider.rmc_status == CM_RMC_FIELDS);
    assert(!strcmp(cm_vehicle_rmc_status_name(provider.rmc_status), "field-count"));
    assert(cm_vehicle_provider_nmea(&provider, epoch, literal, sizeof(literal) - 1, 9002));
    uint64_t old = epoch;
    epoch = cm_vehicle_provider_bind(&provider, CM_VEHICLE_SOURCE_LOCATION);
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(!m.fix.valid);
    assert(cm_vehicle_provider_nmea(&provider, epoch, literal, sizeof(literal) - 1, 9003));
    assert(!cm_vehicle_provider_nmea(&provider, old, broken, sizeof(broken) - 1, 9004));
    cm_vehicle_provider_retire(&provider, CM_VEHICLE_SOURCE_LOCATION, old);
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(m.fix.valid && m.fix.observed_ms == 9003);
    assert(provider.rmc_status == CM_RMC_VALID);
    cm_vehicle_provider_retire(&provider, CM_VEHICLE_SOURCE_LOCATION, epoch);
    cm_vehicle_provider_snapshot(&provider, &m, NULL);
    assert(!m.fix.valid);
    assert(provider.rmc_status == CM_RMC_UNSEEN);
    return 0;
}
