#ifndef CP_SCENE_DECISION_H
#define CP_SCENE_DECISION_H
#include "stock_psf_scene.h"
#include "lane_guidance.h"
#include "exit_topology.h"
#include "guidance_diagram.h"
#include "exit_identifier.h"
/* Internal presentation choices, deliberately separate from OEM enum values. */
typedef enum {
    CP_VIEW_NONE,
    CP_VIEW_FOLLOW,
    CP_VIEW_KDK,
    CP_VIEW_EXIT,
    CP_VIEW_UTURN,
    CP_VIEW_DESTINATION,
    CP_VIEW_PREPARE,
    CP_VIEW_EXCEPTION,
    CP_VIEW_OFFROAD,
    CP_VIEW_COUNT
} cp_guidance_view_t;
typedef struct {
    uint64_t route, maneuver;
    cp_guidance_view_t view;
    unsigned active, available_views, exit_recommended, exit_direction;
    unsigned exit_directions[CR_LANE_CAPACITY], exit_secondary[CR_LANE_CAPACITY];
    /* Stock ExitView identifiers built by the manager (exit_identifier.h);
     * both empty unless the view is CP_VIEW_EXIT. */
    cp_exit_identifiers_t exit_identifiers;
    cp_guidance_diagram_t diagram;
    cr_lane_guidance_t lanes;
    cr_stock_road_style_t style;
    cr_stock_psf_scene_t map;
} cp_scene_decision_t;
enum {
    CP_SCENE_MAGIC = 0x43505343,
    CP_SCENE_VERSION = 7,
    CP_SCENE_HALF_TURN_DEG = 180,
    CP_SCENE_WORD_BYTES = 4,
    CP_SCENE_LANE_POSITION = 0,
    CP_SCENE_LANE_STATUS = 4,
    CP_SCENE_LANE_PRIMARY = 8,
    CP_SCENE_LANE_ANGLES = 12,
    CP_SCENE_LANE_VALUES = 16,
    CP_SCENE_LANE_BYTES = CP_SCENE_LANE_VALUES + CR_LANE_ANGLE_CAPACITY * CP_SCENE_WORD_BYTES,
    CP_SCENE_LANE_COUNT = 136,
    CP_SCENE_LANE_SHOWING = 140,
    CP_SCENE_LANE_COMPLETE = 144,
    CP_SCENE_LANE_EVENT = 148,
    CP_SCENE_AVAILABLE = 152,
    CP_SCENE_EXIT_RECOMMENDED = 156,
    CP_SCENE_EXIT_DIRECTION = 160,
    CP_SCENE_EXIT_DIRECTIONS = 164,
    CP_SCENE_DIAGRAM_EXIT = 196,
    CP_SCENE_DIAGRAM_COUNT = 200,
    CP_SCENE_DIAGRAM_SIDES = 204,
    CP_SCENE_DIAGRAM_MAX_SIDES = MAX_JUNCTION_ANGLES,
    CP_SCENE_EXIT_SECONDARY =
        CP_SCENE_DIAGRAM_SIDES + CP_SCENE_DIAGRAM_MAX_SIDES * CP_SCENE_WORD_BYTES,
    /* Identifier fields: ASCII, NUL-terminated and zero-padded to whole words. */
    CP_SCENE_EXIT_ID_BYTES = (CP_EXIT_IDENTIFIER_CAPACITY + CP_SCENE_WORD_BYTES - 1) /
                             CP_SCENE_WORD_BYTES * CP_SCENE_WORD_BYTES,
    CP_SCENE_EXIT_GENERAL = CP_SCENE_EXIT_SECONDARY + CR_LANE_CAPACITY * CP_SCENE_WORD_BYTES,
    CP_SCENE_EXIT_REDUCED = CP_SCENE_EXIT_GENERAL + CP_SCENE_EXIT_ID_BYTES,
    CP_SCENE_HEADER_BYTES = CP_SCENE_EXIT_REDUCED + CP_SCENE_EXIT_ID_BYTES,
    /* Road record: class, lane count, point count, then x/y/z float points. */
    CP_SCENE_ROAD_CLASS = 0,
    CP_SCENE_ROAD_LANES = CP_SCENE_ROAD_CLASS + CP_SCENE_WORD_BYTES,
    CP_SCENE_ROAD_POINTS = CP_SCENE_ROAD_LANES + CP_SCENE_WORD_BYTES,
    CP_SCENE_ROAD_HEADER_BYTES = CP_SCENE_ROAD_POINTS + CP_SCENE_WORD_BYTES,
    CP_SCENE_POINT_X = 0,
    CP_SCENE_POINT_Y = CP_SCENE_POINT_X + CP_SCENE_WORD_BYTES,
    CP_SCENE_POINT_Z = CP_SCENE_POINT_Y + CP_SCENE_WORD_BYTES,
    CP_SCENE_POINT_BYTES = CP_SCENE_POINT_Z + CP_SCENE_WORD_BYTES,
    CP_SCENE_MAX_BYTES = CP_SCENE_HEADER_BYTES + CR_LANE_CAPACITY * CP_SCENE_LANE_BYTES +
                         CR_PSF_SCENE_ROADS * (CP_SCENE_ROAD_HEADER_BYTES +
                                               CR_STOCK_KDK_MAX_POINTS * CP_SCENE_POINT_BYTES),
    CP_SCENE_MAP = 1,
    CP_SCENE_STYLE = 2,
    CP_SCENE_ACTIVE = 4,
    CP_SCENE_HUD = 8,
    CP_SCENE_DIAGRAM = 16,
    CP_SCENE_HUD_PHONE = 32,
    CP_SCENE_HUD_MAX_SIDES = CR_HUD_MAP_MAX_SIDES,
    CP_SCENE_HUD_EXIT = 84,
    CP_SCENE_HUD_COUNT = 88,
    CP_SCENE_HUD_SIDES = 92,
    CP_SCENE_FLAGS = CP_SCENE_MAP | CP_SCENE_STYLE | CP_SCENE_ACTIVE | CP_SCENE_HUD |
                     CP_SCENE_DIAGRAM | CP_SCENE_HUD_PHONE,
    CP_SCENE_TOKEN_OFFSET = 0,
    CP_SCENE_SIZE_OFFSET = 4,
    CP_SCENE_DATA_OFFSET = 8,
    CP_SCENE_CHUNK_BYTES = CR_PKT_PAYLOAD_SIZE - CP_SCENE_DATA_OFFSET
};
size_t cp_scene_encode(const cp_scene_decision_t *, unsigned char *, size_t);
int cp_scene_decode(const unsigned char *, size_t, cp_scene_decision_t *);
/* Strict ordered transport transaction. A failed transaction never exposes
 * partial geometry. The caller owns presentation-slot copies of the result. */
typedef struct {
    unsigned char bytes[CP_SCENE_MAX_BYTES];
    size_t size, used;
    uint32_t token;
    cp_scene_decision_t current;
    unsigned ready;
} cp_scene_decoder_t;
int cp_scene_receive(cp_scene_decoder_t *, const cr_cmd_t *);
#endif
