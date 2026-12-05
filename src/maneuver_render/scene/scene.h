#ifndef CR_SCENE_H
#define CR_SCENE_H
#include <stddef.h> /* QNX 6.5: establish size_t before stdint/sys/platform. */
#include <stdint.h>
#include "../maneuver.h"
#include "../stock_psf_scene.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Immutable maneuver input. generation identifies scene ownership. */
typedef struct {
    maneuver_state_t maneuver;
    uint64_t generation;
    uint64_t route_generation, maneuver_generation;
    /* Borrowed only for prepare; cached scenes retain owned geometry and key. */
    const cr_stock_psf_scene_t *map;
    uint64_t map_key;
    cr_stock_road_style_t road_style;
} cr_scene_input_t;

typedef struct {
    float projection[16]; /* settled, unpanned camera; no GL context required */
    int compact;
} cr_scene_view_t;

typedef enum { CR_SCENE_ROAD, CR_SCENE_PSF } cr_scene_kind_t;
typedef enum {
    CR_SCENE_FALLBACK_NONE,
    CR_SCENE_FALLBACK_GEOMETRY,
    CR_SCENE_FALLBACK_CAPACITY,
    CR_SCENE_FALLBACK_FRAMING
} cr_scene_fallback_t;

typedef struct {
    cr_scene_kind_t kind;
    unsigned road_class_verified, road_class;
    float camera_x, camera_y, bounds[4];
    float route_elevation;
    float arrow_scale;
    float entry_road_reach, exit_road_reach;
    int framed;
    uint32_t mesh_hash;
    cr_scene_fallback_t fallback;
    const char *psf_failure;
    unsigned builds, paint_count, command_count;
} cr_scene_info_t;

typedef struct cr_scene cr_scene_t;
/* Allocation happens at scene creation, never in paint. A scene owns its
 * geometry; keep separate current/next instances throughout a transition. */
cr_scene_t *cr_scene_create(void);
void cr_scene_destroy(cr_scene_t *scene);
/* Apply the scene material/road extents; leaves the caller's callbacks intact. */
void cr_scene_configure_provider(maneuver_scene_provider_t *provider);
/* Render-thread API (route extrusion uses shared scratch). Returns 1 ready;
 * invalid maneuver/projection returns 0 and invalidates the old scene. A valid
 * maneuver whose road geometry cannot be built returns 0; no old mesh fallback.
 * Identical semantic inputs reuse the scene. Returned pointers are borrowed
 * until the next prepare/destroy. Native framing covers the main route only. */
int cr_scene_prepare(cr_scene_t *scene, const cr_scene_input_t *input, const cr_scene_view_t *view);
const route_path_t *cr_scene_route(const cr_scene_t *scene);
const cr_scene_info_t *cr_scene_info(const cr_scene_t *scene);
/* Returns whether this scene has already prepared this owner, including an
 * unverified style. A transition can retain that decision without late adoption. */
int cr_scene_road_style(const cr_scene_t *, uint64_t route, uint64_t maneuver, cr_stock_road_style_t *);
/* Reproject retained importance/head vertices without rebuilding a scene. */
int cr_scene_project_bounds(const cr_scene_t *scene, const float matrix[16], float important[4],
                            float exit_bounds[4]);
/* Replay prepared pavement only; the native maneuver engine owns route/camera. */
void cr_scene_paint(cr_scene_t *scene, float tx, float ty, float cos_r, float sin_r);

#ifdef __cplusplus
}
#endif
#endif
