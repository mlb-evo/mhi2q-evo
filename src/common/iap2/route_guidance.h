#ifndef IAP2_ROUTE_GUIDANCE_H
#define IAP2_ROUTE_GUIDANCE_H
/*
 * iAP2 route guidance protocol definitions (message IDs live in iap2_messages.h).
 *
 * Field tags were recovered from the MHI3 libesoiap2/dio_manager type-info
 * strings and Apple accessoryd 23G71 (+[ACCNavigationRouteGuidanceUpdateInfo
 * keyForType:]); see docs/rgd/rgd-tlv.md (unpublished research note) for
 * the evidence and open questions.
 * Separate enums keep message namespaces apart even where values coincide.
 */
#include "iap2_messages.h"

/* Identification field carrying RouteGuidanceDisplayComponent. */
enum { IAP2_ID_ROUTE_GUIDANCE_COMPONENT = 0x001e };

/* RouteGuidanceDisplayComponent fields (MHI3 layout, IDs 0-8). */
enum iap2_rgd_component_field {
    IAP2_RGD_COMPONENT_ID = 0,
    IAP2_RGD_COMPONENT_NAME = 1,
    IAP2_RGD_COMPONENT_MAX_CURRENT_ROAD = 2,
    IAP2_RGD_COMPONENT_MAX_DESTINATION = 3,
    IAP2_RGD_COMPONENT_MAX_AFTER_MANEUVER_ROAD = 4,
    IAP2_RGD_COMPONENT_MAX_MANEUVER_DESCRIPTION = 5,
    IAP2_RGD_COMPONENT_MAX_MANEUVER_CAPACITY = 6,
    IAP2_RGD_COMPONENT_MAX_LANE_DESCRIPTION = 7,
    IAP2_RGD_COMPONENT_MAX_LANE_CAPACITY = 8
};

/* Accessory policy advertised in the component. The identifier and limits are
 * the values the retired dio_manager hook advertised and iOS accepted; they are
 * not stock P5092 values (stock Identify has no RGD component). */
#define IAP2_RGD_COMPONENT_IDENTIFIER 0x0010u
/* Component identifiers and limits are big-endian u16 values. */
#define IAP2_RGD_U16_BYTES 2u
#define IAP2_RGD_COMPONENT_NAME_TEXT "RouteGuidanceDisplayComponent"
#define IAP2_RGD_COMPONENT_TEXT_LIMIT_BYTES 0x0100u
#define IAP2_RGD_COMPONENT_STORAGE_CAPACITY 6u

/* StartRouteGuidanceUpdates (0x5200) / Stop (0x5203) fields. */
enum iap2_rgd_start_field {
    IAP2_RGD_START_COMPONENT = 0,
    IAP2_RGD_START_SOURCE_NAME = 1,
    IAP2_RGD_START_SOURCE_SUPPORTS_RG = 2,
    IAP2_RGD_START_SUPPORTS_EXIT_INFO = 3
};

/* RouteGuidanceUpdate (0x5201) fields. */
enum iap2_rgd_update_field {
    IAP2_RGD_UPDATE_COMPONENT = 0x00,
    IAP2_RGD_UPDATE_ROUTE_STATE = 0x01,
    IAP2_RGD_UPDATE_MANEUVER_STATE = 0x02,
    IAP2_RGD_UPDATE_CURRENT_ROAD = 0x03,
    IAP2_RGD_UPDATE_DESTINATION = 0x04,
    IAP2_RGD_UPDATE_ETA = 0x05,
    IAP2_RGD_UPDATE_TIME_REMAINING = 0x06,
    IAP2_RGD_UPDATE_DISTANCE_REMAINING = 0x07,
    IAP2_RGD_UPDATE_DISTANCE_STRING = 0x08,
    IAP2_RGD_UPDATE_DISTANCE_UNITS = 0x09,
    IAP2_RGD_UPDATE_DISTANCE_TO_MANEUVER = 0x0a,
    IAP2_RGD_UPDATE_DISTANCE_TO_MANEUVER_STRING = 0x0b,
    IAP2_RGD_UPDATE_DISTANCE_TO_MANEUVER_UNITS = 0x0c,
    IAP2_RGD_UPDATE_MANEUVER_LIST = 0x0d,
    IAP2_RGD_UPDATE_MANEUVER_COUNT = 0x0e,
    IAP2_RGD_UPDATE_SHOWN_IN_APP = 0x0f,
    IAP2_RGD_UPDATE_LANE_INDEX = 0x10,
    IAP2_RGD_UPDATE_LANE_TOTAL = 0x11,
    IAP2_RGD_UPDATE_LANE_SHOWING = 0x12,
    IAP2_RGD_UPDATE_SOURCE_NAME = 0x13,
    IAP2_RGD_UPDATE_SOURCE_SUPPORTS_RG = 0x14,
    /* iOS 17+ CPRouteGuidance keys 21-26 (destination time zone, stop type,
     * EV destination, reserved). Recognized and intentionally not consumed. */
    IAP2_RGD_UPDATE_IGNORED_FIRST = 0x15,
    IAP2_RGD_UPDATE_IGNORED_LAST = 0x1a
};

/* RouteGuidanceState (MHI3 ERouteGuidanceState). */
enum iap2_rgd_route_state {
    IAP2_RGD_ROUTE_NO_ROUTE = 0,
    IAP2_RGD_ROUTE_SET = 1,
    IAP2_RGD_ROUTE_ARRIVED = 2,
    IAP2_RGD_ROUTE_LOADING = 3,
    IAP2_RGD_ROUTE_LOCATING = 4,
    IAP2_RGD_ROUTE_REROUTING = 5,
    IAP2_RGD_ROUTE_PROCEED_TO_ROUTE = 6
};

/* RouteGuidanceManeuverUpdate (0x5202) fields. */
enum iap2_rgd_maneuver_field {
    IAP2_RGD_MANEUVER_COMPONENT = 0x00,
    IAP2_RGD_MANEUVER_INDEX = 0x01,
    IAP2_RGD_MANEUVER_DESCRIPTION = 0x02,
    IAP2_RGD_MANEUVER_TYPE = 0x03,
    IAP2_RGD_MANEUVER_AFTER_ROAD = 0x04,
    IAP2_RGD_MANEUVER_DISTANCE_BETWEEN = 0x05,
    IAP2_RGD_MANEUVER_DISTANCE_STRING = 0x06,
    IAP2_RGD_MANEUVER_DISTANCE_UNITS = 0x07,
    IAP2_RGD_MANEUVER_DRIVING_SIDE = 0x08,
    IAP2_RGD_MANEUVER_JUNCTION_TYPE = 0x09,
    IAP2_RGD_MANEUVER_JUNCTION_ANGLE = 0x0a,
    IAP2_RGD_MANEUVER_EXIT_ANGLE = 0x0b,
    IAP2_RGD_MANEUVER_LINKED_LANE_GUIDANCE = 0x0c,
    IAP2_RGD_MANEUVER_EXIT_INFO = 0x0d
};

/* LaneGuidanceInformation (0x5204) fields. */
/* accNav maneuver values, mirrored by ManeuverMapper.java. */
enum { IAP2_RGD_JUNCTION_INTERSECTION = 0, IAP2_RGD_JUNCTION_ROUNDABOUT = 1 };
enum iap2_rgd_maneuver_type {
    IAP2_RGD_MT_NOT_SET = -1,
    IAP2_RGD_MT_NO_TURN = 0,
    IAP2_RGD_MT_LEFT_TURN = 1,
    IAP2_RGD_MT_RIGHT_TURN = 2,
    IAP2_RGD_MT_STRAIGHT_AHEAD = 3,
    IAP2_RGD_MT_U_TURN = 4,
    IAP2_RGD_MT_FOLLOW_ROAD = 5,
    IAP2_RGD_MT_ENTER_ROUNDABOUT = 6,
    IAP2_RGD_MT_EXIT_ROUNDABOUT = 7,
    IAP2_RGD_MT_OFF_RAMP = 8,
    IAP2_RGD_MT_ON_RAMP = 9,
    IAP2_RGD_MT_ARRIVE_END_OF_NAVIGATION = 10,
    IAP2_RGD_MT_START_ROUTE = 11,
    IAP2_RGD_MT_ARRIVE_AT_DESTINATION = 12,
    IAP2_RGD_MT_KEEP_LEFT = 13,
    IAP2_RGD_MT_KEEP_RIGHT = 14,
    IAP2_RGD_MT_ENTER_FERRY = 15,
    IAP2_RGD_MT_EXIT_FERRY = 16,
    IAP2_RGD_MT_CHANGE_FERRY = 17,
    IAP2_RGD_MT_START_ROUTE_WITH_U_TURN = 18,
    IAP2_RGD_MT_U_TURN_AT_ROUNDABOUT = 19,
    IAP2_RGD_MT_LEFT_TURN_AT_END = 20,
    IAP2_RGD_MT_RIGHT_TURN_AT_END = 21,
    IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT = 22,
    IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT = 23,
    IAP2_RGD_MT_ARRIVE_DESTINATION_LEFT = 24,
    IAP2_RGD_MT_ARRIVE_DESTINATION_RIGHT = 25,
    IAP2_RGD_MT_U_TURN_WHEN_POSSIBLE = 26,
    IAP2_RGD_MT_ARRIVE_END_OF_DIRECTIONS = 27,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_1 = 28,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_2 = 29,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_3 = 30,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_4 = 31,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_5 = 32,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_6 = 33,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_7 = 34,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_8 = 35,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_9 = 36,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_10 = 37,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_11 = 38,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_12 = 39,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_13 = 40,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_14 = 41,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_15 = 42,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_16 = 43,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_17 = 44,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_18 = 45,
    IAP2_RGD_MT_ROUNDABOUT_EXIT_19 = 46,
    IAP2_RGD_MT_SHARP_LEFT_TURN = 47,
    IAP2_RGD_MT_SHARP_RIGHT_TURN = 48,
    IAP2_RGD_MT_SLIGHT_LEFT_TURN = 49,
    IAP2_RGD_MT_SLIGHT_RIGHT_TURN = 50,
    IAP2_RGD_MT_CHANGE_HIGHWAY = 51,
    IAP2_RGD_MT_CHANGE_HIGHWAY_LEFT = 52,
    IAP2_RGD_MT_CHANGE_HIGHWAY_RIGHT = 53,
};

enum iap2_rgd_lane_field {
    IAP2_RGD_LANE_COMPONENT = 0,
    IAP2_RGD_LANE_INDEX = 1,
    IAP2_RGD_LANE_INFORMATION = 2,
    IAP2_RGD_LANE_DESCRIPTION = 3
};

/* LaneInformation group fields inside IAP2_RGD_LANE_INFORMATION. */
enum iap2_rgd_lane_information_field {
    IAP2_RGD_LANE_INFO_POSITION = 0,
    IAP2_RGD_LANE_INFO_STATUS = 1,
    IAP2_RGD_LANE_INFO_ANGLE = 2,
    IAP2_RGD_LANE_INFO_HIGHLIGHT = 3
};

/* Local unavailable-angle convention used for lane presentation. MHI3 also
 * defaults absent exit angles to this value. It is not evidence that a phone
 * sent an exit-angle TLV; maneuver decoding preserves actual wire presence.
 * iOS has also been observed sending this value as laneAngleHighlight. */
#define IAP2_RGD_ANGLE_NONE 1000

/* Phone-to-accessory route guidance updates. */
static inline int iap2_rgd_update_message(unsigned id) {
    return id == IAP2_MSG_ROUTE_GUIDANCE_UPDATE || id == IAP2_MSG_ROUTE_GUIDANCE_MANEUVER_UPDATE ||
           id == IAP2_MSG_LANE_GUIDANCE_UPDATE;
}

#endif
