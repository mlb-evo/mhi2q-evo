#ifndef CP_EXIT_RECORDS_H
#define CP_EXIT_RECORDS_H
#include "exit_model.h"
#include <stdint.h>
/* Port of the P5092 libPathfinderApp ExitView lane-record builder (3FAFB8):
 * one junction's lane data becomes the records cp_exit_model_add consumes.
 * Three native paths: explicit lane connections, a two-direction lane split
 * (A2ACC4) and the special-lane mask layout (A2AA60). Pure data: no map,
 * phone or firmware state. Differentially tested against native ARM
 * emulation (tools/firmware/emulate_p5092_exit_records.py). */

enum {
    CP_EXIT_RECORDS_CONNECTION_CAPACITY = 32,
    CP_EXIT_RECORDS_CAPACITY = 64,
    CP_EXIT_RECORDS_DIRECTION_SLOTS = CP_EXIT_MODEL_DIRECTION_LIMIT
};
/* Native return of 3FAFB8. */
enum { CP_EXIT_RECORDS_DERIVED = 0, CP_EXIT_RECORDS_CONNECTED = 1 };
/* Connection types 0..CP_EXIT_RECORDS_TYPE_LIMIT become the record kind
 * through the identity table at 0x157A224; other types become ordinary.
 * CP_EXIT_KIND_FLAGGED is also the kind of special lanes. */
enum { CP_EXIT_RECORDS_TYPE_LIMIT = 5 };
/* A2AA60 lays the special-lane blocks out in this direction value. */
enum { CP_EXIT_RECORDS_SPECIAL_DIRECTION = 8 };

/* NLLaneConnectionInfo bytes +4..+8. */
typedef struct {
    uint8_t type, forced, from, direction, to;
} cp_exit_connection_t;
/* Lane bitmask object (A24050): lane count (0 is read as 1) and bits. */
typedef struct {
    uint8_t count;
    uint32_t mask;
} cp_exit_lane_mask_t;
/* Native lane-data object consumed by 3FAFB8 (field offsets in comments). */
typedef struct {
    unsigned connection_count; /* +12, elements via +8 */
    cp_exit_connection_t connections[CP_EXIT_RECORDS_CONNECTION_CAPACITY];
    uint8_t entrance_lanes;                                  /* +28 */
    uint16_t direction_mask;                                 /* +30, bit per outgoing direction */
    int8_t route;                                            /* +32, route direction */
    uint8_t split_bias;                                      /* +33, tie-break of the lane split */
    uint8_t outgoing_lanes[CP_EXIT_RECORDS_DIRECTION_SLOTS]; /* via +44, by direction */
    uint8_t special[2];                                      /* +64, +65 */
    cp_exit_lane_mask_t special_entrance, special_exit;      /* +68/+72, +76/+80 */
} cp_exit_junction_t;

/* Records of a junction in native order. lane_override is the native third
 * argument: a positive value replaces the entrance lane count and disables
 * the connection path. Returns CP_EXIT_RECORDS_DERIVED/CONNECTED, or
 * CP_EXIT_MODEL_CAPACITY when the native result would not fit (count is then
 * 0). A derived result may hold no records. */
int cp_exit_records_build(const cp_exit_junction_t *, int lane_override, cp_exit_record_t *records,
                          unsigned *count);
#endif
