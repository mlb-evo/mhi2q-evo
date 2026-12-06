#ifndef CR_STOCK_EXIT_ROAD_SCENE_H
#define CR_STOCK_EXIT_ROAD_SCENE_H
#include "stock_exit_road.h"
#include "stock_original.h"
/* The complete stock ExitView scene of one identifier: the meshes of the road
 * slots and markings, the 3D arrows and the camera. */
enum {
    /* Road slots plus the ramp and triangle marking builders. */
    CR_EXIT_SCENE_LAYERS = CR_EXIT_ROAD_SLOTS + 2
};
typedef struct {
    const cr_stock_exit_road_mesh_t *mesh;
    unsigned texture; /* CR_EXIT_TEXTURE_* */
} cr_stock_exit_scene_layer_t;
typedef struct {
    cr_stock_kdk_camera_t camera;
    cr_stock_road_properties_t road;
    cr_stock_exit_road_meshes_t meshes;
    cr_stock_exit_markings_t markings;
    unsigned arrow_count;
    cr_stock_exit_arrow_route_t routes[CR_EXIT_ROAD_ARROW_CAPACITY];
    cr_stock_kdk_arrow_t arrows[CR_EXIT_ROAD_ARROW_CAPACITY];
    cr_stock_specular_uniforms_t uniforms[CR_EXIT_ROAD_ARROW_CAPACITY];
} cr_stock_exit_road_scene_t;
/* Decodes the general identifier (cp_exit_model_parse) and builds every part
 * of 0x1376524: the strips of each axis collection, their slot meshes, the leg's
 * markings and its arrows. Arrows take RecommendedArrowFillColor, since only
 * recommended rows carry one. The static camera is centred for the entrance
 * stage (136DF38); native camera motion over the later stages is not ported.
 * Atomic: on failure the scene is cleared and must not be drawn. Uses static
 * working storage: one caller thread (the render thread). */
int cr_stock_exit_road_scene(const cr_stock_kdk_t *, const char *identifier, unsigned width,
                             unsigned height, cr_stock_exit_road_scene_t *out);
/* The scene's meshes in the draw order of 136FAB0 (road, HOV, transitions,
 * border, between, kind 10, ramp and triangle markings) with the texture each
 * builder's material selects (EAC9E4 ids, texture switch EB0854). Kind 10 uses
 * BetweenMarkingTextureSolid. Ground (DrawGround 0), guard rails (GuardRails 0)
 * and lane highlights (LaneHighlights 0) are hidden in the embedded profile. */
void cr_stock_exit_road_scene_layers(const cr_stock_exit_road_scene_t *,
                                     cr_stock_exit_scene_layer_t out[CR_EXIT_SCENE_LAYERS]);
#endif
