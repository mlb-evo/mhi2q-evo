#ifndef CM_VEHICLE_PROVIDER_H
#define CM_VEHICLE_PROVIDER_H
#include "vehicle_measurements.h"
enum cm_vehicle_rmc_status {
    CM_RMC_UNSEEN,
    CM_RMC_FRAMING,
    CM_RMC_FIELDS,
    CM_RMC_STATUS,
    CM_RMC_MODE,
    CM_RMC_COORDINATE,
    CM_RMC_SPEED,
    CM_RMC_COURSE,
    CM_RMC_VALID,
    CM_RMC_VALID_ESTIMATED
};
const char *cm_vehicle_rmc_status_name(enum cm_vehicle_rmc_status);
enum cm_vehicle_source {
    CM_VEHICLE_SOURCE_KOMBI,
    CM_VEHICLE_SOURCE_GENERAL,
    CM_VEHICLE_SOURCE_DYNAMIC,
    CM_VEHICLE_SOURCE_LOCATION,
    CM_VEHICLE_SOURCE_COUNT
};
struct cm_vehicle_identity {
    unsigned engine_valid, engine;
};
/* Caller serializes access. All values are owned; no firmware pointers escape
 * a callback. Source epochs are independent of phone/session epochs. */
struct cm_vehicle_provider {
    uint64_t next_epoch, epochs[CM_VEHICLE_SOURCE_COUNT], revision;
    struct cm_vehicle_raw_measurements raw;
    struct cm_vehicle_identity identity;
    struct cm_vehicle_nmea gga, rmc;
    struct cp_nav_fix fix;
    enum cm_vehicle_rmc_status rmc_status;
};
uint64_t cm_vehicle_provider_bind(struct cm_vehicle_provider *, enum cm_vehicle_source);
int cm_vehicle_provider_accept(const struct cm_vehicle_provider *, enum cm_vehicle_source,
                               uint64_t);
void cm_vehicle_provider_retire(struct cm_vehicle_provider *, enum cm_vehicle_source, uint64_t);
void cm_vehicle_provider_snapshot(const struct cm_vehicle_provider *,
                                  struct cm_vehicle_measurements *, struct cm_vehicle_identity *);
int cm_vehicle_provider_nmea(struct cm_vehicle_provider *, uint64_t epoch, const char *, size_t,
                             uint64_t now);
#endif
