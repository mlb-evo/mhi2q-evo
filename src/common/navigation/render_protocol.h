/*
 * CarPlay Cluster Renderer - TCP Command Protocol
 *
 * Fixed 48-byte packets over TCP :19800.
 * External clients send commands; renderer acts autonomously.
 *
 * Copyright (c) 2026 LuKa (@LuKa_dev)
 */

#ifndef CR_PROTOCOL_H
#define CR_PROTOCOL_H

#include <stdint.h>

#define CR_TCP_PORT 19800
#define CR_PKT_SIZE 48
#define CR_PKT_HEADER_SIZE 2
#define CR_PKT_PAYLOAD_SIZE (CR_PKT_SIZE - CR_PKT_HEADER_SIZE)

/* Command IDs (Java -> renderer, except where noted) */
#define CMD_MANEUVER 0x01   /* New maneuver -- engine transitions automatically */
#define CMD_SCREENSHOT 0x02 /* Save framebuffer as PPM */
#define CMD_SHUTDOWN 0x03   /* Graceful exit */
#define CMD_DEBUG 0x05      /* Toggle debug overlay */
#define CMD_PROGRESS                                                                               \
    0x06 /* Arrow progress: payload[0]=remaining level(0-16), [1]=mode, [2]=phase */
#define CMD_CLEAR                                                                                  \
    0x07 /* Blank the popup (CarPlay/route off) — drop maneuver+progress,                        \
          * render fully transparent.  Keeps the link; renderer stays alive. */
#define CMD_VISIBLE_AREA                                                                           \
    0x08 /* payload: x,y,w,h as four BE u16; source pixels, top-left origin                        \
          */

/* Renderer -> Java events (high bit set to distinguish from commands) */
#define EVT_HEARTBEAT 0x80     /* Renderer alive, sent every 1 s; empty payload */
#define EVT_READY 0x81         /* EGL/render initialized; safe to send first command */
#define EVT_FRAME_READY 0x82   /* At least one maneuver frame has been swapped */
#define EVT_FRAME_CLEARED 0x83 /* CMD_CLEAR processed; later FRAME_READY belongs to new content */
/* HUD result payload (BE): token u32, route/maneuver u64, remaining lease u16,
 * side count u8, zero u8, exit + up to ten side i16 signed half-degree angles.
 * Sides exclude entry/selected exit; unused fields/tail zero. VALID=1 accepts;
 * flags=0 withdraws by token (zero means clear barrier). Lease never renews input. */
#define EVT_HUD_MAP                                                                                \
    0x84 /* Owned semantic geometry only, independent of animated scene selection. */
enum {
    CR_HUD_MAP_WITHDRAWN = 0,
    CR_HUD_MAP_VALID = 1,
    CR_HUD_MAP_MIN_SIDES = 1,
    CR_HUD_MAP_ROUTE_ENDS = 2,
    CR_HUD_MAP_TOKEN = 0,
    CR_HUD_MAP_ROUTE = 4,
    CR_HUD_MAP_MANEUVER = 12,
    CR_HUD_MAP_LEASE_MS = 20,
    CR_HUD_MAP_COUNT = 22,
    CR_HUD_MAP_EXIT = 24,
    CR_HUD_MAP_SIDES = 26,
    CR_HUD_MAP_ANGLE_BYTES = 2,
    CR_HUD_MAP_ANGLE_SCALE = 2,
    CR_HUD_MAP_MAX_SIDES = (CR_PKT_PAYLOAD_SIZE - CR_HUD_MAP_SIDES) / CR_HUD_MAP_ANGLE_BYTES,
    CR_HUD_MAP_USED_BYTES = CR_HUD_MAP_SIDES + CR_HUD_MAP_ANGLE_BYTES * CR_HUD_MAP_MAX_SIDES
};

/* Independent lane guidance; 0x09..0x0b are retired scene-road commands.
 * BEGIN: token u32 [0..3], count [4], complete [5], showing [6], event i32 [8..11].
 * LANE: token [0..3], record [4], position u16 [5..6], status [7], angle count [8],
 *       primary i16 [9..10], up to 16 signed-degree angles [11..42].
 * COMMIT: token [0..3]. All integers are big-endian.
 * No MANEUVER record in this transaction. Unknown angles (including +/-1000),
 * missing status/position (255/65535) and incomplete lists remain explicit.
 */
#define CMD_LANES_BEGIN 0x0c
#define CMD_LANES_LANE 0x0d
#define CMD_LANES_COMMIT 0x0e

/* Timestamped navigation evidence, independent of scene geometry. Four records
 * form one BEGIN/FIX/GEOMETRY/COMMIT batch. All integers are big-endian. */
#define CMD_NAV_BEGIN 0x0f
#define CMD_NAV_FIX 0x10
#define CMD_NAV_GEOMETRY 0x11
#define CMD_NAV_COMMIT 0x12
/* Manager-owned complete semantic scene, forwarded unchanged by Java. */
#define CMD_SCENE_BEGIN 0x13
#define CMD_SCENE_DATA 0x14
#define CMD_SCENE_COMMIT 0x15
#define CR_NAV_OWNER_FLAG 0x80 /* PROGRESS in an atomic MANEUVER pair only */
enum {
    CR_NAV_TOKEN_OFFSET = 0,
    CR_NAV_ROUTE_OFFSET = 4,
    CR_NAV_MANEUVER_OFFSET = 12,
    CR_NAV_DISTANCE_AT_OFFSET = 20,
    CR_NAV_DISTANCE_OFFSET = 28,
    CR_NAV_FLAGS_OFFSET = 32,
    CR_NAV_FIX_EPOCH_OFFSET = 4,
    CR_NAV_FIX_AT_OFFSET = 12,
    CR_NAV_LAT_OFFSET = 20,
    CR_NAV_LON_OFFSET = 24,
    CR_NAV_COURSE_OFFSET = 28,
    CR_NAV_SPEED_OFFSET = 32,
    CR_NAV_FIX_VALID_OFFSET = 36,
    CR_NAV_ICON_OFFSET = 4,
    CR_NAV_COUNT_OFFSET = 5,
    CR_NAV_EXIT_OFFSET = 6,
    CR_NAV_ANGLES_OFFSET = 8,
    CR_NAV_ANGLE_BYTES = 2,
    CR_NAV_OWNER_ROUTE_OFFSET = 11,
    CR_NAV_OWNER_MANEUVER_OFFSET = 19,
    CR_NAV_BATCH_RECORDS = 4
};
enum {
    CR_NAV_ACTIVE = 1,
    CR_NAV_HAS_EXIT = 2,
    CR_NAV_HAS_SIDES = 4,
    CR_NAV_FLAGS_ALL = CR_NAV_ACTIVE | CR_NAV_HAS_EXIT | CR_NAV_HAS_SIDES
};

/* 48-byte command packet */
typedef struct {
    uint8_t cmd;                          /* CMD_* */
    uint8_t flags;                        /* CMD_MANEUVER: bit flags (MAN_FLAG_*) */
    uint8_t payload[CR_PKT_PAYLOAD_SIZE]; /* command-specific data */
} cr_cmd_t;

/*
 * CMD_MANEUVER payload layout:
 *   [0]      u8   icon (ICON_* constant)
 *   [1]      i8   direction (-1, 0, +1)
 *   [2..3]   i16  exit_angle (big-endian; degrees, or half-degrees with BAP_GEOMETRY)
 *   [4]      u8   driving_side (0=RHT, 1=LHT)
 *   [5]      u8   junction_count (0..18)
 *   [6..41]  i16  junction_angles[] (big-endian, same angle units, up to 18)
 *
 * Optional progress extension (flags & 0x20):
 *   MANEUVER [42], PROGRESS [2]: 0=off, 1=fill, 2=blink low, 3=blink high.
 *   Legacy level/mode retained. Explicit blink phase comes from Java/HUD.
 *   Unknown state or inconsistent mode shows the quiet (off) arrow.
 *   Without this extension, mode 1 fills the arrow; all other modes are off.
 *
 *   [43]     u8   reserved (zero); retired view selector
 *
 * Optional (when MAN_FLAG_PROGRESS set):
 *   [44]     u8   remaining_level (0..16)
 *   [45]     u8   progress_mode  (0=off, 1=on; legacy mode 2 has no phase, treated as off)
 */
/* CMD_MANEUVER flags (in cr_cmd_t.flags) */
/* Command 0x04 and maneuver flag bit 0x01 are retired; do not reuse. */
#define MAN_FLAG_PROGRESS 0x02     /* Progress level/mode in payload[44..45] */
#define MAN_FLAG_REFRESH 0x08      /* replace latest maneuver geometry, preserve transition */
#define MAN_FLAG_BAP_GEOMETRY 0x04 /* signed half-degrees; no snap unless SNAP_TO_ROAD */
#define MAN_FLAG_SNAP_TO_ROAD 0x10 /* raw roundabout roads include active exit: allow snap */

/* Payload offsets; mirrored by RendererServer.java. Byte 43 remains reserved. */
#define CR_MAN_ICON_OFFSET 0
#define CR_MAN_DIRECTION_OFFSET 1
#define CR_MAN_EXIT_ANGLE_OFFSET 2
#define CR_MAN_DRIVING_SIDE_OFFSET 4
#define CR_MAN_JUNCTION_COUNT_OFFSET 5
#define CR_MAN_JUNCTIONS_OFFSET 6
#define CR_MAN_PROGRESS_STATE_OFFSET 42
#define CR_MAN_PROGRESS_LEVEL_OFFSET 44
#define CR_MAN_PROGRESS_MODE_OFFSET 45
#define CR_MAN_ANGLE_BYTES 2
#define CR_MAN_MAX_JUNCTIONS                                                                       \
    ((CR_MAN_PROGRESS_STATE_OFFSET - CR_MAN_JUNCTIONS_OFFSET) / CR_MAN_ANGLE_BYTES)

#define CR_MAN_ICON(p) ((p)[CR_MAN_ICON_OFFSET])
#define CR_MAN_DIRECTION(p) ((int8_t)(p)[CR_MAN_DIRECTION_OFFSET])
#define CR_MAN_EXIT_ANGLE(p)                                                                       \
    ((int16_t)(((p)[CR_MAN_EXIT_ANGLE_OFFSET] << 8) | (p)[CR_MAN_EXIT_ANGLE_OFFSET + 1]))
#define CR_MAN_DRIVING_SIDE(p) ((p)[CR_MAN_DRIVING_SIDE_OFFSET])
#define CR_MAN_JUNC_COUNT(p) ((p)[CR_MAN_JUNCTION_COUNT_OFFSET])
#define CR_MAN_JUNC_ANGLE(p, i)                                                                    \
    ((int16_t)(((p)[CR_MAN_JUNCTIONS_OFFSET + (i)*CR_MAN_ANGLE_BYTES] << 8) |                      \
               (p)[CR_MAN_JUNCTIONS_OFFSET + (i)*CR_MAN_ANGLE_BYTES + 1]))

/* Exact-distance snapshot extension. Not a display mode. MANEUVER with this
 * bit is held until its following PROGRESS snapshot arrives. PROGRESS carries
 * signed BE int32 metres at [3..6], approach span at [7..10]. -1 means unknown.
 * Retired maneuver byte 43 is not reused. */
#define CR_DISTANCE_FLAG 0x40
/* Legacy tint values retained for wire/harness compatibility; not displayed
 * by stock-color KDK. Exact distance still travels in the same record. */
#define CR_PROGRESS_FLAG 0x20
#define CR_PROGRESS_OFF 0
#define CR_PROGRESS_FILL 1
#define CR_PROGRESS_BLINK_LOW 2
#define CR_PROGRESS_BLINK_HIGH 3
#define CR_PROGRESS_LEVEL_OFFSET 0
#define CR_PROGRESS_MODE_OFFSET 1
#define CR_PROGRESS_STATE_OFFSET 2
#define CR_PROGRESS_DISTANCE_OFFSET 3
#define CR_PROGRESS_SPAN_OFFSET 7
#define CR_DISTANCE_UNKNOWN (-1)

/* Display configuration.
 *
 * CR_DISPLAYABLE_ID = 98 — OUR OWN displayable, NOT the stock route-guidance
 * slot (20).  Picked from the free range 61-99 (above the semantic enum whose
 * max is 60=HUD_MAP_VIEW, below the KDK ids 100-102, so still inside the DM's
 * supported id range).  We open a managed screen window with ID_STRING="98" (via
 * screen_manage_window into the DisplayManager group).  98 has no stock owner →
 * no collision war with native nav (the old id-20 takeover / flapping is gone).
 *
 * Context routing is NO LONGER done here.  The Java patch declares cluster
 * contexts dc[80]={98,101,102,99} (nav: maneuver over the KDK backings + CarPlay
 * map) / dc[81]={99} (map only) in DisplayManagerMIB2High and switches between them
 * (AltScreenModule).  This renderer only creates the managed window + draws; it
 * runs NO dmdt.  (altscreen_render draws the CarPlay map on id 99.)
 *
 * On shutdown screen_destroy_window vacates m_surfaceSources[98]; Java switches
 * the cluster back to the stock context (dc[74]). */
#define CR_DISPLAYABLE_ID 98 /* our own cluster displayable (managed window, ID_STRING="98") */
#define CR_CONTEXT_ID 80     /* Java-declared cluster context {98,102,101} (informational) */
#define CR_DISPLAY_ID 1      /* 0=main (LVDS1), 1=cluster (LVDS2) */
#define CR_DEFAULT_WIDTH 328
#define CR_DEFAULT_HEIGHT 181 /* 180px content + 1px ECC annotation row */
#define CR_TARGET_FPS 30

/* Big-screen popup crop within the 328x180 content area (excludes ECC row).
 * Also the safe default until Java sends the active stage's visible area. */
#define CR_POPUP_X 59
#define CR_POPUP_Y 27
#define CR_POPUP_W 210
#define CR_POPUP_H 153

#endif /* CR_PROTOCOL_H */
