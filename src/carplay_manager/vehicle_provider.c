#include "vehicle_provider.h"
#include <string.h>
#include "../common/iap2/nmea.h"

enum { NMEA_DECIMAL_MAX_WHOLE = 1000000, NMEA_MAP_MAX_SPEED_KNOTS = 1000 };

/* Deliberately strict decimal parser: no sign, NaN, infinity, exponent or locale.
 * Retain seven fractional digits; additional decimal digits may be discarded. */
static int decimal(const char *p, size_t n, uint64_t *out) {
    uint64_t whole = 0, fraction = 0, scale = CP_NAV_COORD_SCALE;
    size_t i = 0;
    if (!n || p[0] < '0' || p[0] > '9') {
        return 0;
    }
    while (i < n && p[i] >= '0' && p[i] <= '9') {
        unsigned digit = (unsigned)(p[i++] - '0');
        if (whole > (NMEA_DECIMAL_MAX_WHOLE - digit) / 10) {
            return 0;
        }
        whole = whole * 10 + digit;
    }
    if (i < n) {
        if (p[i++] != '.' || i == n) {
            return 0;
        }
        for (; i < n; ++i) {
            if (p[i] < '0' || p[i] > '9') {
                return 0;
            }
            scale /= 10;
            fraction += (unsigned)(p[i] - '0') * scale;
        }
    }
    *out = whole * CP_NAV_COORD_SCALE + fraction;
    return 1;
}
static int coordinate(const char *p, size_t n, char hemisphere, int longitude, int32_t *out) {
    uint64_t value;
    size_t integer = longitude ? CP_NMEA_LON_INTEGER_DIGITS : CP_NMEA_LAT_INTEGER_DIGITS;
    if (n < integer || (n > integer && p[integer] != '.') || !decimal(p, n, &value)) {
        return 0;
    }
    uint64_t degree = value / ((uint64_t)CP_NMEA_DEGREE_MINUTES * CP_NAV_COORD_SCALE);
    uint64_t minutes = value % ((uint64_t)CP_NMEA_DEGREE_MINUTES * CP_NAV_COORD_SCALE);
    unsigned limit = longitude ? 180 : 90;
    if (minutes >= (uint64_t)CP_NMEA_MINUTES_PER_DEGREE * CP_NAV_COORD_SCALE || degree > limit ||
        (degree == limit && minutes)) {
        return 0;
    }
    if ((longitude && hemisphere != 'E' && hemisphere != 'W') ||
        (!longitude && hemisphere != 'N' && hemisphere != 'S')) {
        return 0;
    }
    int32_t result =
        (int32_t)(degree * CP_NAV_COORD_SCALE +
                  (minutes + CP_NMEA_MINUTES_PER_DEGREE / 2) / CP_NMEA_MINUTES_PER_DEGREE);
    *out = hemisphere == 'S' || hemisphere == 'W' ? -result : result;
    return 1;
}
static struct cp_nav_fix position(const char *sentence, size_t size, uint64_t epoch, uint64_t now,
                                  enum cm_vehicle_rmc_status *status) {
    *status = CM_RMC_FRAMING;
    struct cp_nav_fix fix = {0};
    const char *fields[CP_RMC_MAX_FIELDS];
    size_t lengths[CP_RMC_MAX_FIELDS];
    if (iap2_vehicle_nmea_type(sentence, size) != IAP2_LOCATION_GPRMC) {
        return fix;
    }
    *status = CM_RMC_FIELDS;
    unsigned count = 0;
    size_t begin = 0;
    for (size_t i = 0; i < size; ++i) {
        if (sentence[i] != ',' && sentence[i] != '*') {
            continue;
        }
        if (count == CP_RMC_MAX_FIELDS) {
            return fix;
        }
        fields[count] = sentence + begin;
        lengths[count++] = i - begin;
        begin = i + 1;
        if (sentence[i] == '*') {
            break;
        }
    }
    if (count < CP_RMC_REQUIRED_FIELDS) {
        return fix;
    }
    *status = CM_RMC_STATUS;
    if (lengths[CP_RMC_STATUS] != 1 || fields[CP_RMC_STATUS][0] != CP_NMEA_STATUS_ACTIVE) {
        return fix;
    }
    /* The owned P5092 EsoPosProviderFull source emits E for GGA quality 6.
     * Admit its estimated position with the same numeric/freshness/matching
     * checks; this does not certify GNSS accuracy or admit simulated/manual
     * data. See docs/re/firmware/p5092-navigation-evidence.md
     * (unpublished research note). */
    *status = CM_RMC_MODE;
    int estimated = 0;
    if (count > CP_RMC_MODE &&
        (lengths[CP_RMC_MODE] != 1 || (fields[CP_RMC_MODE][0] != CP_RMC_MODE_AUTONOMOUS &&
                                       fields[CP_RMC_MODE][0] != CP_RMC_MODE_DIFFERENTIAL &&
                                       fields[CP_RMC_MODE][0] != CP_RMC_MODE_ESTIMATED))) {
        return fix;
    }
    if (count > CP_RMC_MODE) {
        estimated = fields[CP_RMC_MODE][0] == CP_RMC_MODE_ESTIMATED;
    }
    uint64_t speed, course;
    *status = CM_RMC_COORDINATE;
    if (lengths[CP_RMC_NS] != 1 || lengths[CP_RMC_EW] != 1 ||
        !coordinate(fields[CP_RMC_LATITUDE], lengths[CP_RMC_LATITUDE], fields[CP_RMC_NS][0], 0,
                    &fix.latitude_e7) ||
        !coordinate(fields[CP_RMC_LONGITUDE], lengths[CP_RMC_LONGITUDE], fields[CP_RMC_EW][0], 1,
                    &fix.longitude_e7)) {
        return (struct cp_nav_fix){0};
    }
    *status = CM_RMC_SPEED;
    if (!decimal(fields[CP_RMC_SPEED_KNOTS], lengths[CP_RMC_SPEED_KNOTS], &speed) ||
        speed > (uint64_t)NMEA_MAP_MAX_SPEED_KNOTS * CP_NAV_COORD_SCALE) {
        return (struct cp_nav_fix){0};
    }
    *status = CM_RMC_COURSE;
    if (!decimal(fields[CP_RMC_COURSE], lengths[CP_RMC_COURSE], &course) ||
        course >= (uint64_t)CP_NMEA_CIRCLE_DEGREES * CP_NAV_COORD_SCALE) {
        return (struct cp_nav_fix){0};
    }
    uint64_t denominator = (uint64_t)CP_NMEA_SECONDS_PER_HOUR * CP_NAV_COORD_SCALE;
    fix.speed_mm_s = (uint32_t)((speed * CP_NMEA_METRES_PER_NAUTICAL_MILE * CP_NAV_SPEED_SCALE +
                                 denominator / 2) /
                                denominator);
    uint64_t divisor = CP_NAV_COORD_SCALE / CP_NAV_COURSE_SCALE;
    fix.course_mdeg = (uint32_t)((course + divisor / 2) / divisor) %
                      (CP_NMEA_CIRCLE_DEGREES * CP_NAV_COURSE_SCALE);
    fix.source_epoch = epoch;
    fix.observed_ms = now;
    fix.valid = 1;
    *status = estimated ? CM_RMC_VALID_ESTIMATED : CM_RMC_VALID;
    return fix;
}

int cm_vehicle_provider_accept(const struct cm_vehicle_provider *p, enum cm_vehicle_source source,
                               uint64_t epoch) {
    return (unsigned)source < CM_VEHICLE_SOURCE_COUNT && epoch && p->epochs[source] == epoch;
}
void cm_vehicle_provider_retire(struct cm_vehicle_provider *p, enum cm_vehicle_source source,
                                uint64_t epoch) {
    if (!cm_vehicle_provider_accept(p, source, epoch)) {
        return;
    }
    p->epochs[source] = 0;
    if (source == CM_VEHICLE_SOURCE_KOMBI) {
        memset(&p->raw.total_range, 0, sizeof(p->raw.total_range));
        memset(&p->raw.range_1, 0, sizeof(p->raw.range_1));
        memset(&p->raw.temperature, 0, sizeof(p->raw.temperature));
        memset(&p->identity, 0, sizeof(p->identity));
    } else if (source == CM_VEHICLE_SOURCE_GENERAL) {
        p->raw.tank_validity = p->raw.reverse_validity = p->raw.standstill_validity = 0;
    } else if (source == CM_VEHICLE_SOURCE_DYNAMIC) {
        p->raw.speed_validity = 0;
        p->raw.park_valid = p->raw.parked = 0;
        p->raw.park_observed_ms = 0;
        memset(&p->raw.real_speed, 0, sizeof(p->raw.real_speed));
        memset(&p->raw.display_speed, 0, sizeof(p->raw.display_speed));
    } else {
        memset(&p->gga, 0, sizeof(p->gga));
        memset(&p->rmc, 0, sizeof(p->rmc));
        memset(&p->fix, 0, sizeof(p->fix));
        p->rmc_status = CM_RMC_UNSEEN;
    }
    if (p->raw.generation != UINT64_MAX) {
        ++p->raw.generation;
    }
}
uint64_t cm_vehicle_provider_bind(struct cm_vehicle_provider *p, enum cm_vehicle_source source) {
    if ((unsigned)source >= CM_VEHICLE_SOURCE_COUNT || p->next_epoch == UINT64_MAX ||
        p->raw.generation == UINT64_MAX ||
        (p->epochs[source] && p->raw.generation == UINT64_MAX - 1)) {
        return 0;
    }
    cm_vehicle_provider_retire(p, source, p->epochs[source]);
    uint64_t epoch = ++p->next_epoch;
    p->epochs[source] = epoch;
    ++p->raw.generation;
    return epoch;
}
void cm_vehicle_provider_snapshot(const struct cm_vehicle_provider *p,
                                  struct cm_vehicle_measurements *out,
                                  struct cm_vehicle_identity *identity) {
    if (out) {
        cm_vehicle_measurements_normalize(&p->raw, out);
        out->gga = p->gga;
        out->rmc = p->rmc;
        out->fix = p->fix;
    }
    if (identity) {
        *identity = p->identity;
    }
}
int cm_vehicle_provider_nmea(struct cm_vehicle_provider *p, uint64_t epoch, const char *sentence,
                             size_t size, uint64_t now) {
    if (!cm_vehicle_provider_accept(p, CM_VEHICLE_SOURCE_LOCATION, epoch) ||
        p->revision == UINT64_MAX) {
        return 0;
    }
    /* A malformed replacement RMC revokes numeric map assistance immediately;
     * it must not silently retain the previous valid numeric fix. Raw iAP2
     * sentence forwarding retains its established checksum/ownership contract. */
    if (sentence && size >= CP_NMEA_NAME_BYTES && !memcmp(sentence, "$GPRMC", CP_NMEA_NAME_BYTES)) {
        p->fix = position(sentence, size, epoch, now, &p->rmc_status);
    }
    unsigned type = iap2_vehicle_nmea_type(sentence, size);
    struct cm_vehicle_nmea *value;
    if (type == IAP2_LOCATION_GPGGA) {
        value = &p->gga;
    } else if (type == IAP2_LOCATION_GPRMC) {
        value = &p->rmc;
    } else {
        return 0;
    }
    memcpy(value->sentence, sentence, size);
    value->sentence[size] = 0;
    value->size = size;
    value->observed_ms = now;
    value->revision = ++p->revision;
    return 1;
}

const char *cm_vehicle_rmc_status_name(enum cm_vehicle_rmc_status status) {
    switch (status) {
    case CM_RMC_UNSEEN:
        return "unseen";
    case CM_RMC_FRAMING:
        return "framing-or-checksum";
    case CM_RMC_FIELDS:
        return "field-count";
    case CM_RMC_STATUS:
        return "status";
    case CM_RMC_MODE:
        return "mode";
    case CM_RMC_COORDINATE:
        return "coordinate";
    case CM_RMC_SPEED:
        return "speed";
    case CM_RMC_COURSE:
        return "course";
    case CM_RMC_VALID:
        return "valid";
    case CM_RMC_VALID_ESTIMATED:
        return "valid-estimated";
    }
    return "unknown";
}
