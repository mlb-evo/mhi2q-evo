#ifndef CR_STOCK_EXIT_SCENE_H
#define CR_STOCK_EXIT_SCENE_H
#include "stock_exitview.h"
#include "stock_exit_axis.h"
#include "stock_exit_strip.h"
#include "../common/navigation/stock_psf_scene.h"
enum {
    CR_EXIT_LAST_ENTRANCE_STAGE = 1,
    CR_EXIT_SINGLE_SOURCES = 3 + 2,
    CR_EXIT_SINGLE_BATCHES = CR_EXIT_SINGLE_SOURCES * CR_EXIT_TEXTURES,
    CR_EXIT_FAN_ARROWS = 2 * CR_LANE_CAPACITY,
    CR_EXIT_FAN_SOURCES = 3 + 2 * CP_EXIT_BRANCH_CAPACITY,
    CR_EXIT_FAN_BATCHES = CR_EXIT_FAN_SOURCES * CR_EXIT_TEXTURES,
    CR_EXIT_SINGLE_SURFACE_VERTICES = CR_EXIT_CURVE_STRIP_VERTICES * CR_LANE_CAPACITY,
    CR_EXIT_SINGLE_SURFACE_INDICES = CR_EXIT_CURVE_STRIP_INDICES * CR_LANE_CAPACITY,
    CR_EXIT_LAYOUT_SURFACE_VERTICES = CR_EXIT_CURVE_STRIP_VERTICES * (CR_LANE_CAPACITY + 1),
    CR_EXIT_LAYOUT_SURFACE_INDICES = CR_EXIT_CURVE_STRIP_INDICES * (CR_LANE_CAPACITY + 1)
};
typedef struct {
    unsigned vertex_count, index_count;
    cr_stock_kdk_point_t positions[CR_EXIT_LAYOUT_SURFACE_VERTICES];
    float uv[CR_EXIT_LAYOUT_SURFACE_VERTICES][2];
    unsigned short indices[CR_EXIT_LAYOUT_SURFACE_INDICES];
} cr_stock_exit_surface_mesh_t;
typedef struct {
    cr_stock_exit_surface_mesh_t mesh;
    unsigned source, texture;
} cr_stock_exit_surface_t;
typedef struct {
    /* Raw native binder samples, including shared endpoints. XYZ is planar;
     * the binder's height is applied by the shared arrow mesh compiler. */
    cr_stock_kdk_path_t body;
    cr_stock_kdk_point_t tip;
} cr_stock_exit_route_t;
typedef struct {
    cr_stock_kdk_camera_t camera;
    cr_stock_road_properties_t road;
    cr_stock_specular_uniforms_t uniforms[CR_EXIT_FAN_ARROWS];
    cr_stock_kdk_arrow_t arrows[CR_EXIT_FAN_ARROWS];
    cr_stock_exit_route_t routes[CR_EXIT_FAN_ARROWS];
    cr_stock_exit_surface_t surfaces[CR_EXIT_FAN_BATCHES];
    unsigned count, surface_count;
    unsigned recommended_arrows;
} cr_stock_exit_single_scene_t;
/* Complete constant-lane single-axis geometry, not lane-transition inference.
 * Direction and ordered lane/recommendation data are manager-resolved. Native
 * caller 13735D8 uses ArrowLength from the start of the outgoing source axis.
 * Every source's UV phase and native subdivision depth are retained.
 * Failure clears counts; partial output must not be drawn. No map/phone IO. */
int cr_stock_exit_single_compile(const cr_stock_kdk_t *, unsigned direction, unsigned lanes,
                                 unsigned recommended, unsigned width, unsigned height,
                                 cr_stock_exit_single_scene_t *out);
/* Resolved constant-count group with different entrance/outgoing origins.
 * Native stages 0/1 use entrance positions; 2/3/4 use outgoing positions.
 * The static initial camera centers the entrance group. No affiliation or
 * opening/closing-width policy is inferred here. */
int cr_stock_exit_single_group_compile(const cr_stock_kdk_t *, unsigned direction,
                                       const cp_exit_lane_group_t *, unsigned width,
                                       unsigned height, cr_stock_exit_single_scene_t *out);
/* Common entrance plus ordinary outgoing branches, including one shared boundary lane. Shared
 * incoming dash boundaries stop at stage 3; only within-branch markings continue. Uses resolved
 * memberships, without map IO, raw-angle matching or gore hatching. */
int cr_stock_exit_fan_compile(const cr_stock_kdk_t *, const cp_exit_lane_fan_t *, unsigned width,
                              unsigned height, cr_stock_exit_single_scene_t *out);
/* Confirmed PSF fork with two approach lanes or a dedicated 2+1 split:
 * keep the manager's lane memberships and recommendations on the map axes. */
int cr_stock_exit_psf_compile(const cr_stock_kdk_t *, const cp_exit_lane_fan_t *,
                              const cr_stock_psf_scene_t *, unsigned width, unsigned height,
                              cr_stock_exit_single_scene_t *out);
/* Pure prepared-row geometry, independent of live source admission. One outer
 * lane opens/closes across native prefix stage 1->2; all rows use one outgoing
 * direction. Each endpoint has its own explicit group origin, as in native
 * prepared rows. Endpoint positions and width rules must be explicit, not inferred
 * from current lane count, phone updates or map road class. */
int cr_stock_exit_lane_layout_compile(const cr_stock_kdk_t *, const cp_exit_lane_layout_t *,
                                      unsigned width, unsigned height,
                                      cr_stock_exit_single_scene_t *);
#endif
