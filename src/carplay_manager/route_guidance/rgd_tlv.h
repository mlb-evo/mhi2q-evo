#ifndef CM_RGD_TLV_H
#define CM_RGD_TLV_H
/*
 * Decoders for RouteGuidanceUpdate (0x5201), RouteGuidanceManeuverUpdate
 * (0x5202) and LaneGuidanceInformation (0x5204). Each decoder takes one whole
 * control CSM (header included) and records only the fields present in it.
 */
#include "../../common/iap2/route_guidance.h"
#include <stddef.h>
#include <stdint.h>

/* Storage policy (bounded copies), not protocol limits. */
#define RGD_MAX_MANEUVER_LIST 16u
#define RGD_MAX_COMPONENTS 8u
#define RGD_MAX_LANES 8u
#define RGD_MAX_LANE_ANGLES 16u
#define RGD_MAX_JUNCTION_ANGLES 16u
#define RGD_TEXT_BYTES 256u
#define RGD_SHORT_TEXT_BYTES 64u
#define RGD_EXIT_INFO_BYTES 257u

struct rgd_lane {
    uint16_t position;
    int16_t direction; /* laneAngleHighlight, else first angle, else IAP2_RGD_ANGLE_NONE */
    uint8_t status;
    uint8_t angle_count;
    int16_t angles[RGD_MAX_LANE_ANGLES];
    char description[RGD_SHORT_TEXT_BYTES];
};

enum rgd_update_present {
    RGD_UPD_COMPONENT_IDS = 1u << 0,
    RGD_UPD_ROUTE_STATE = 1u << 1,
    RGD_UPD_MANEUVER_STATE = 1u << 2,
    RGD_UPD_CURRENT_ROAD = 1u << 3,
    RGD_UPD_DESTINATION = 1u << 4,
    RGD_UPD_ETA = 1u << 5,
    RGD_UPD_TIME_REMAINING = 1u << 6,
    RGD_UPD_DISTANCE_REMAINING = 1u << 7,
    RGD_UPD_DISTANCE_STRING = 1u << 8,
    RGD_UPD_DISTANCE_UNITS = 1u << 9,
    RGD_UPD_DIST_TO_MANEUVER = 1u << 10,
    RGD_UPD_DIST_TO_MANEUVER_STR = 1u << 11,
    RGD_UPD_DIST_TO_MANEUVER_UNITS = 1u << 12,
    RGD_UPD_MANEUVER_COUNT = 1u << 13,
    RGD_UPD_MANEUVER_LIST = 1u << 14,
    RGD_UPD_SHOWN_IN_APP = 1u << 15,
    RGD_UPD_LANE_INDEX = 1u << 16,
    RGD_UPD_LANE_TOTAL = 1u << 17,
    RGD_UPD_LANE_SHOWING = 1u << 18,
    RGD_UPD_SOURCE_NAME = 1u << 19,
    RGD_UPD_SOURCE_SUPPORTS_RG = 1u << 20
};

struct rgd_update {
    uint32_t present;
    uint16_t component_ids[RGD_MAX_COMPONENTS];
    uint16_t component_count;
    uint8_t route_state, maneuver_state, distance_units, dist_to_maneuver_units;
    uint8_t shown_in_app, lane_showing, source_supports_rg;
    uint16_t maneuver_count, lane_index, lane_total;
    uint32_t distance_remaining, dist_to_maneuver;
    uint64_t eta, time_remaining;
    char current_road[RGD_TEXT_BYTES], destination[RGD_TEXT_BYTES];
    char distance_string[RGD_SHORT_TEXT_BYTES], dist_to_maneuver_string[RGD_SHORT_TEXT_BYTES];
    char source_name[RGD_SHORT_TEXT_BYTES];
    uint16_t maneuver_list[RGD_MAX_MANEUVER_LIST];
    uint16_t maneuver_list_count;
};

enum rgd_maneuver_present {
    RGD_MAN_COMPONENT_IDS = 1u << 0,
    RGD_MAN_INDEX = 1u << 1,
    RGD_MAN_DESCRIPTION = 1u << 2,
    RGD_MAN_TYPE = 1u << 3,
    RGD_MAN_AFTER_ROAD = 1u << 4,
    RGD_MAN_DISTANCE_BETWEEN = 1u << 5,
    RGD_MAN_DISTANCE_STRING = 1u << 6,
    RGD_MAN_DISTANCE_UNITS = 1u << 7,
    RGD_MAN_DRIVING_SIDE = 1u << 8,
    RGD_MAN_JUNCTION_TYPE = 1u << 9,
    RGD_MAN_JUNCTION_ANGLES = 1u << 10,
    RGD_MAN_EXIT_ANGLE = 1u << 11,
    RGD_MAN_EXIT_INFO = 1u << 13
};

struct rgd_maneuver {
    uint32_t present;
    uint16_t component_ids[RGD_MAX_COMPONENTS];
    uint16_t component_count;
    uint16_t index;
    uint8_t type, distance_units, driving_side, junction_type;
    int16_t exit_angle;
    int16_t junction_angles[RGD_MAX_JUNCTION_ANGLES];
    uint16_t junction_angle_count;
    uint32_t distance_between;
    char description[RGD_TEXT_BYTES], after_road[RGD_TEXT_BYTES];
    char distance_string[RGD_SHORT_TEXT_BYTES];
    uint16_t exit_info_bytes;
    char exit_info[RGD_EXIT_INFO_BYTES];
};

enum rgd_lane_present {
    RGD_LANE_COMPONENT_IDS = 1u << 0,
    RGD_LANE_GUIDANCE_INDEX = 1u << 1,
    RGD_LANE_INFORMATIONS = 1u << 2,
    RGD_LANE_GUIDANCE_DESC = 1u << 3
};

struct rgd_lane_guidance {
    uint32_t present;
    uint16_t component_ids[RGD_MAX_COMPONENTS];
    uint16_t component_count;
    uint16_t index;
    struct rgd_lane lanes[RGD_MAX_LANES];
    uint8_t lane_count;
    uint8_t complete; /* full, explicit ordered lane snapshot; no truncation */
    char description[RGD_SHORT_TEXT_BYTES];
};

/* Return -1 when the CSM header or any TLV framing is malformed: the whole
 * delta is rejected and nothing may be cached. Otherwise return the number of
 * unknown (forward-compatible) TLVs skipped. Output is always initialized. */
int rgd_parse_update(const unsigned char *message, size_t n, struct rgd_update *out);
int rgd_parse_maneuver(const unsigned char *message, size_t n, struct rgd_maneuver *out);
int rgd_parse_lane_guidance(const unsigned char *message, size_t n, struct rgd_lane_guidance *out);
#endif
