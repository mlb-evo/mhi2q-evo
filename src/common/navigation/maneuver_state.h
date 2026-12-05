#ifndef CP_MANEUVER_STATE_H
#define CP_MANEUVER_STATE_H
#include "render_protocol.h"
/* Renderer icon types */
#define ICON_NONE 0            /* no icon / not set */
#define ICON_APPROACH 1        /* approach junction; junction_angles = side streets */
#define ICON_TURN 2            /* exit_angle = turn degrees; junction_angles = side streets */
#define ICON_UTURN 3           /* direction from driving_side */
#define ICON_MERGE 4           /* legacy merge; direction: 1=right, -1=left */
#define ICON_EXIT 5            /* off-ramp exit; direction: 1=right, -1=left */
#define ICON_ROUNDABOUT 6      /* exit_angle + junction_angles */
#define ICON_ARRIVED 7         /* direction: -1=left, 0=center, 1=right */
#define ICON_LANE_CHANGE 8     /* offset path, without a highway continuation */
#define ICON_ROUNDABOUT_EXIT 9 /* departure stage: partial ring + exit */
#define ICON_COUNT 10

#define MAX_JUNCTION_ANGLES CR_MAN_MAX_JUNCTIONS

/* Maneuver state decoded from the TCP command */
typedef struct {
    int icon;         /* ICON_* constant */
    float exit_angle; /* signed degrees, including exact BAP half-degree bins */
    int direction;    /* -1=left, 0=center, 1=right (ICON_MERGE/LANE_CHANGE/ARRIVED) */
    int driving_side; /* 0=RHT, 1=LHT */
    float junction_angles[MAX_JUNCTION_ANGLES]; /* signed degrees */
    int junction_angle_count;                   /* number of valid entries */
    int bap_geometry; /* inhibit snap (BAP roads or missing/typed exit fallback) */
} maneuver_state_t;

#endif
