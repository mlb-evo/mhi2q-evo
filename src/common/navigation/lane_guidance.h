#ifndef CP_LANE_GUIDANCE_H
#define CP_LANE_GUIDANCE_H
#include <stdint.h>
#define CR_LANE_CAPACITY 8
#define CR_LANE_ANGLE_CAPACITY 16
/* Existing lane presentation roles, preserved by the RGD/BAP adapter. */
enum { CR_LANE_POSSIBLE = 1, CR_LANE_RECOMMENDED = 2 };
typedef struct {
    uint16_t position;
    uint8_t status, angle_count;
    int16_t primary, angles[CR_LANE_ANGLE_CAPACITY];
} cr_lane_record_t;
typedef struct {
    int32_t event_index;
    uint8_t count, showing, complete;
    cr_lane_record_t lanes[CR_LANE_CAPACITY];
} cr_lane_guidance_t;
#endif
