#include "vehicle_measurements.h"
#include <float.h>
#include <string.h>

static int value_valid(const struct cm_vehicle_bc_value *v, int state_required) {
    return v->present && cm_vehicle_dsi_valid(v->validity) &&
           (!state_required || v->state == CM_VEHICLE_BC_VALID) && v->value >= -DBL_MAX &&
           v->value <= DBL_MAX &&
           (v->unit == CM_VEHICLE_UNIT_METRIC || v->unit == CM_VEHICLE_UNIT_IMPERIAL);
}
static uint16_t unsigned_round(double value) {
    if (value <= 0) {
        return 0;
    }
    if (value >= UINT16_MAX) {
        return UINT16_MAX;
    }
    return (uint16_t)(value + 0.5);
}
static uint16_t range_km(const struct cm_vehicle_bc_value *v) {
    return unsigned_round(v->unit == CM_VEHICLE_UNIT_IMPERIAL ? v->value * 1.609344 : v->value);
}
void cm_vehicle_measurements_normalize(const struct cm_vehicle_raw_measurements *raw,
                                       struct cm_vehicle_measurements *out) {
    memset(out, 0, sizeof(*out));
    if (!raw || !raw->generation) {
        return;
    }
    out->generation = raw->generation;
    const struct cm_vehicle_bc_value *range =
        value_valid(&raw->total_range, 1) ? &raw->total_range : &raw->range_1;
    if (value_valid(range, 1)) {
        out->status.valid |= IAP2_VEHICLE_RANGE;
        out->status.range_km = range_km(range);
    }
    /* P5092 stock AbstractBCComponent trusts callback validity here. The
     * temperature.state field may remain unset on a real Kombi. */
    if (value_valid(&raw->temperature, 0)) {
        double c = raw->temperature.unit == CM_VEHICLE_UNIT_IMPERIAL
                       ? (raw->temperature.value - 32.0) * 5.0 / 9.0
                       : raw->temperature.value;
        double dc = c * 10.0;
        if (dc >= INT16_MIN && dc <= INT16_MAX) {
            out->status.valid |= IAP2_VEHICLE_TEMPERATURE;
            /* Math.round in the reference Java provider rounds ties toward
             * positive infinity; the iAP2 whole-degree codec separately rounds
             * half away from zero. Preserve both distinct conversion steps. */
            int rounded = (int)dc;
            if (dc >= 0 && dc - rounded >= 0.5) {
                ++rounded;
            } else if (dc < 0 && rounded - dc > 0.5) {
                --rounded;
            }
            out->status.temperature_deci_c = (int16_t)rounded;
        }
    }
    if (raw->tank_present && cm_vehicle_dsi_valid(raw->tank_validity)) {
        out->status.valid |= IAP2_VEHICLE_RANGE_WARNING;
        out->status.range_warning = !!raw->fuel_warning;
    }
    out->reverse_valid = cm_vehicle_dsi_valid(raw->reverse_validity);
    out->reverse = out->reverse_valid && raw->reverse;
    out->standstill_valid = cm_vehicle_dsi_valid(raw->standstill_validity);
    out->standstill = out->standstill_valid && raw->standstill;
    out->park_valid = raw->park_valid;
    out->parked = raw->parked;
    out->park_observed_ms = raw->park_observed_ms;
    const struct cm_vehicle_bc_value *speed =
        value_valid(&raw->real_speed, 1) ? &raw->real_speed : &raw->display_speed;
    if (cm_vehicle_dsi_valid(raw->speed_validity) && value_valid(speed, 1)) {
        double km_h =
            speed->unit == CM_VEHICLE_UNIT_IMPERIAL ? speed->value * 1.609344 : speed->value;
        uint16_t cm_s = unsigned_round(km_h * 100000.0 / 3600.0);
        out->speed_valid = 1;
        out->speed_mm_s = (uint32_t)cm_s * 10u;
        out->speed_observed_ms = speed->observed_ms;
    }
}
int cm_vehicle_engine_type(int present, int validity, int dsi_engine, unsigned *out) {
    if (!out || !present || !cm_vehicle_dsi_valid(validity)) {
        return 0;
    }
    switch (dsi_engine) {
    case CM_VEHICLE_ENGINE_GASOLINE:
        *out = IAP2_VEHICLE_ENGINE_GASOLINE;
        return 1;
    case CM_VEHICLE_ENGINE_DIESEL:
        *out = IAP2_VEHICLE_ENGINE_DIESEL;
        return 1;
    case CM_VEHICLE_ENGINE_ELECTRIC:
        *out = IAP2_VEHICLE_ENGINE_ELECTRIC;
        return 1;
    case CM_VEHICLE_ENGINE_CNG:
        *out = IAP2_VEHICLE_ENGINE_CNG;
        return 1;
    default:
        /* The legacy PETROL/GAS categories do not distinguish every modern
         * fuel type; in particular GAS must not silently become CNG. */
        return 0;
    }
}
