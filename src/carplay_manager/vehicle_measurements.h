#ifndef CM_VEHICLE_MEASUREMENTS_H
#define CM_VEHICLE_MEASUREMENTS_H
#include "vehicle_session.h"
/* The shipping Java patch suppresses the native fuel offer while the phone
 * owns guidance, allowing RangeWarning in this sole deployment profile. */
#define CM_VEHICLE_STATUS_SUPPORTED IAP2_VEHICLE_ALL

/* P5092 DSI ConstantValue namespaces. Attribute IDs are not COMM method IDs
 * or iAP2 field tags. These measurements belong to the manager provider. */
enum cm_vehicle_kombi_attribute {
    CM_VEHICLE_KOMBI_VIEW_OPTIONS = 4,
    CM_VEHICLE_KOMBI_RANGE_1 = 8,
    CM_VEHICLE_KOMBI_TEMPERATURE = 65,
    CM_VEHICLE_KOMBI_TOTAL_RANGE = 69
};
enum cm_vehicle_general_attribute {
    CM_VEHICLE_GENERAL_TANK = 4,
    CM_VEHICLE_GENERAL_REVERSE = 20,
    CM_VEHICLE_GENERAL_STANDSTILL = 22
};
enum cm_vehicle_dynamic_attribute {
    CM_VEHICLE_DYNAMIC_HIGH_FREQUENCY = 14,
    CM_VEHICLE_DYNAMIC_MID_FREQUENCY = 15
};
enum cm_vehicle_dsi_gear { CM_VEHICLE_DSI_GEAR_PARK = 1 };
enum cm_vehicle_dsi_validity {
    CM_VEHICLE_DSI_VALID = 1,
    CM_VEHICLE_DSI_CONFIRM = 0x80,
    CM_VEHICLE_BC_VALID = 1
};
static inline int cm_vehicle_dsi_valid(int validity) {
    return (validity & ~CM_VEHICLE_DSI_CONFIRM) == CM_VEHICLE_DSI_VALID;
}
enum cm_vehicle_dsi_unit { CM_VEHICLE_UNIT_METRIC = 0, CM_VEHICLE_UNIT_IMPERIAL = 1 };
enum cm_vehicle_dsi_engine {
    CM_VEHICLE_ENGINE_NOT_INSTALLED = 0,
    CM_VEHICLE_ENGINE_PETROL = 1,
    CM_VEHICLE_ENGINE_GAS = 2,
    CM_VEHICLE_ENGINE_ELECTRIC = 3,
    CM_VEHICLE_ENGINE_UNKNOWN = 4,
    CM_VEHICLE_ENGINE_NOT_SUPPORTED = 5,
    CM_VEHICLE_ENGINE_DIESEL = 6,
    CM_VEHICLE_ENGINE_GASOLINE = 7,
    CM_VEHICLE_ENGINE_CNG = 8,
    CM_VEHICLE_ENGINE_LPG = 9
};
/* Semantic inputs, copied out of the native callback before it returns.
 * present describes a non-null DSI value; validity describes that callback.
 * Acquisition time is CLOCK_MONOTONIC, never GNSS UTC or Java wall time. */
struct cm_vehicle_bc_value {
    int present, validity, state, unit;
    double value;
    uint64_t observed_ms;
};
struct cm_vehicle_raw_measurements {
    uint64_t generation;
    struct cm_vehicle_bc_value total_range, range_1, temperature, real_speed, display_speed;
    int speed_validity;
    int tank_present, tank_validity, fuel_warning;
    int reverse_validity, reverse;
    int standstill_validity, standstill;
    unsigned park_valid, parked;
    uint64_t park_observed_ms;
};
/* Pure normalization. Does not refresh acquisition times, cache invalid
 * callbacks, infer forward gear, or derive speed from GNSS. */
void cm_vehicle_measurements_normalize(const struct cm_vehicle_raw_measurements *,
                                       struct cm_vehicle_measurements *);
/* Returns false for absent, unsupported or ambiguous engine types. No default
 * gasoline/diesel assumption. Output is an iAP2 engine value only on success. */
int cm_vehicle_engine_type(int present, int validity, int dsi_engine, unsigned *iap2_engine);
#endif
