#ifndef CR_STOCK_EXIT_ROAD_H
#define CR_STOCK_EXIT_ROAD_H
#include "stock_exit_axis.h"
#include "stock_exit_strip.h"
#include "stock_exitview.h"
#include "stock_resources.h"
#include "../common/navigation/exit_model.h"
#include "../common/navigation/exit_topology.h"
/* Stock ExitView road strips and their mesh slots (P5092 libPathfinderApp
 * 0x1376524). A strip is an axis segment with the upper offsets of its bands
 * at both ends and a band vector, walked downward from that edge. Band kinds
 * beyond those in stock_exit_strip.h are named by the pattern length their
 * pass uses (13FF674). Kind 10's mesh builder takes BetweenMarkingTextureSolid
 * (material 8, EB0854): a solid line between lanes. */
enum {
    CR_EXIT_BAND_RAMP = 6,     /* RampMarkingPatternLength */
    CR_EXIT_BAND_HOV = 9,      /* HOVLanePatternLength */
    CR_EXIT_BAND_KIND_10 = 10, /* BetweenMarkingPatternLength */
    CR_EXIT_BAND_KINDS = 11
};
/* Mesh builders 0x136E3D4 creates, in the order they are drawn into here:
 * kinds 0 and 9 (136DBEC); kinds 7, 6 and 10 (136DB34); kinds 1-4 and 8
 * (13FFA3C); the border pass (13FF51C). */
enum {
    CR_EXIT_SLOT_ROAD,
    CR_EXIT_SLOT_HOV,
    CR_EXIT_SLOT_BETWEEN,
    CR_EXIT_SLOT_KIND_10,
    CR_EXIT_SLOT_TRANSITION,
    CR_EXIT_SLOT_BORDER,
    CR_EXIT_ROAD_SLOTS
};
enum {
    /* Prefix plus one group per direction of each leg; a linked maneuver
     * enters the second leg through the first leg's route direction. */
    CR_EXIT_ROAD_GROUP_CAPACITY = 1 + CP_EXIT_MODEL_LEG_CAPACITY * CP_EXIT_MODEL_DIRECTION_CAPACITY,
    /* Prefix entrance, shoulder and ramp; two segments per branch, three for
     * the second leg's entrance (bend, shoulder, ramp). */
    CR_EXIT_ROAD_STRIP_CAPACITY =
        3 + 2 * CP_EXIT_MODEL_LEG_CAPACITY * CP_EXIT_MODEL_DIRECTION_CAPACITY + 1,
    /* Per row: lane, boundary and at most two transition bands. */
    CR_EXIT_ROAD_BAND_CAPACITY = 4 * CP_EXIT_MODEL_RECORD_CAPACITY,
    /* Host capacity; the native builder's 16-bit indices bound it. */
    CR_EXIT_ROAD_MESH_VERTICES = 2048,
    CR_EXIT_ROAD_MESH_INDICES = 3 * CR_EXIT_ROAD_MESH_VERTICES
};
typedef struct {
    float start, end; /* widths at the strip's start and end */
    unsigned kind;
} cr_stock_exit_band_t;
typedef struct {
    cr_stock_exit_curve_t curve;
    unsigned depth;
    float edge[2];
    unsigned band_count;
    cr_stock_exit_band_t bands[CR_EXIT_ROAD_BAND_CAPACITY];
} cr_stock_exit_road_strip_t;
typedef struct {
    unsigned count, group_count;
    unsigned groups[CR_EXIT_ROAD_GROUP_CAPACITY];     /* strips of the prefix, then each branch */
    unsigned group_legs[CR_EXIT_ROAD_GROUP_CAPACITY]; /* leg of each group's collection */
    cr_stock_exit_road_strip_t strips[CR_EXIT_ROAD_STRIP_CAPACITY];
} cr_stock_exit_road_t;
typedef struct {
    unsigned vertex_count, index_count;
    cr_stock_kdk_point_t positions[CR_EXIT_ROAD_MESH_VERTICES];
    float uv[CR_EXIT_ROAD_MESH_VERTICES][2];
    unsigned short indices[CR_EXIT_ROAD_MESH_INDICES];
} cr_stock_exit_road_mesh_t;
typedef struct {
    cr_stock_exit_road_mesh_t slots[CR_EXIT_ROAD_SLOTS];
} cr_stock_exit_road_meshes_t;
/* An axis collection as 1370CEC reads it: its segments, with stages and the
 * transition mark (+3C), and the inclusive range of the leg's prepared rows
 * drawn along it. */
typedef struct {
    unsigned leg, first_row, last_row;
    cr_stock_exit_axis_t axis;
} cr_stock_exit_collection_t;
/* 13795F8: the prefix collection over every row of the first leg (136D914:
 * entrance, marked shoulder, ramp), then one collection per direction of the
 * first leg, in its order, over that direction's rows (13719B8). Branches
 * start at the prefix end frame; a first leg whose directions are exactly
 * bifurcation left then right uses bifurcation angles, and a single maneuver
 * then also single-segment axes. A linked maneuver draws the first leg's
 * route direction as the second leg's entrance over all its rows: a
 * parallel road when the first leg's directions are 8 and 9 into 9, or 7
 * and 8 into 7 (13692C4), otherwise the bend, shoulder and ramp of the route
 * angle. The second leg's branches (+0x190) follow with exit angles from the
 * entrance end, turned by the route angle after a parallel road. Additional
 * lanes and legs with header bit 1 or 2 (136935C selects other prefix and
 * road producers for them) are refused. */
int cr_stock_exit_road_axes(const cr_stock_kdk_t *, const cp_exit_model_t *,
                            cr_stock_exit_collection_t out[CR_EXIT_ROAD_GROUP_CAPACITY],
                            unsigned *count);
/* 1370CEC: appends one strip per segment as a new group. Its edge is the
 * first row's position at the segment's stages; each row then adds its lane
 * band (HOV for flagged records), the opening or closing transition on the
 * last marked segment (136D67C, 137B5CC), and the between (event style 2),
 * ramp (3), taper gap (7) and kind 10 (8) markings of its boundary events
 * (1368F24). Atomic: on failure the road is unchanged. */
int cr_stock_exit_road_collection(const cr_stock_kdk_t *, const cp_exit_prepared_t *,
                                  const cr_stock_exit_collection_t *, cr_stock_exit_road_t *road);
/* Mesh builders 688 and 692 of 0x136E3D4, which 137566C draws into. */
typedef struct {
    cr_stock_exit_road_mesh_t ramp, triangle;
} cr_stock_exit_markings_t;
/* 137566C for each leg, in event order, along its entrance: the prefix for
 * the first leg, the first collection of the second leg for a linked
 * maneuver. A branch boundary event (style 6) draws a triangle marking along
 * the last TriangleMarkingLength of the entrance. An edge fork event (4:
 * between pattern, 5: ramp pattern) draws, when RampMarkings is set, a ramp
 * marking along the end of the entrance's last marked segment; its length is
 * the share of Shoulder1Length after which a reference S-curve one lane pitch
 * wide leaves the border and half the ramp marking (EB0BD0). Each marking
 * follows the event's row position plus its offset, entrance before the
 * marked segment and outgoing after it (1375080). Atomic: on failure both
 * slots are empty. */
int cr_stock_exit_road_markings(const cr_stock_kdk_t *, const cp_exit_model_t *,
                                const cr_stock_exit_collection_t *collections, unsigned count,
                                cr_stock_exit_markings_t *out);
enum { CR_EXIT_ROAD_ARROW_CAPACITY = CP_EXIT_MODEL_LEG_CAPACITY * CP_EXIT_MODEL_RECORD_CAPACITY };
/* An arrow body as 13735D8 collects it for a row of a leg: the lane centre
 * line along the leg's entrance (the prefix, or the second leg's entrance),
 * then along its direction's branch up to ArrowLength, where the
 * ArrowHeadLength head ends at the tip (13730A0). The first leg's route into
 * a linked maneuver has no branch of its own: it ends at the prefix without
 * a head, and its tip stays unset (zero). */
typedef struct {
    unsigned leg, row;
    int head;
    cr_stock_kdk_path_t body;
    cr_stock_kdk_point_t tip;
} cr_stock_exit_arrow_route_t;
/* 13737AC with the 3D arrows of the embedded profile (ArrowUse3DArrow): one
 * arrow per recommended row of each leg, in leg and row order; when any row
 * of either leg is forced, only forced rows (the configuration default at
 * +1577 is constant 1). Atomic: on failure count is 0. */
int cr_stock_exit_road_arrows(const cr_stock_kdk_t *, const cp_exit_model_t *,
                              const cr_stock_exit_collection_t *collections, unsigned count,
                              cr_stock_exit_arrow_route_t out[CR_EXIT_ROAD_ARROW_CAPACITY],
                              unsigned *arrow_count);
/* 136DF38 for leg 0 without additional lanes: the camera centre of a stage
 * from the recommended rows' positions among all rows' positions, both
 * scaled by the lane pitch, sorted and distinct (cr_stock_exitview_center). */
int cr_stock_exit_road_center(const cr_stock_kdk_t *, const cp_exit_model_t *, unsigned stage,
                              float *out);
/* The still camera's x offset, as ARM_VIEW 136FF64 passes it to the camera
 * tracks: the entrance centre, or the mean of the entrance and outgoing
 * centres when they lie more than the lane pitch (EB06B8) apart. The stock
 * build task 137DE6C evaluates the tracks once, at t = 0, where they return
 * this point; the side-road offset only bends the tracks after t = 0. */
int cr_stock_exit_road_camera_center(const cr_stock_kdk_t *, const cp_exit_model_t *, float *out);
/* Draws every strip as 0x1376524 does. Repeating kinds carry the road length
 * drawn before the strip: along the prefix, then along each branch from the
 * prefix end (13FFDF4); the second leg's branches continue from the end of
 * its entrance, its first group. Strips whose start coincides with another
 * control point are skipped (EAEA5C). Atomic: on failure every slot is
 * empty. */
int cr_stock_exit_road_emit(const cr_stock_kdk_t *, const cr_stock_exit_road_t *,
                            cr_stock_exit_road_meshes_t *out);
#endif
