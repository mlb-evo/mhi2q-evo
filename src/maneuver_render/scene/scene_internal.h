#ifndef CR_SCENE_INTERNAL_H
#define CR_SCENE_INTERNAL_H
#include "scene.h"
#include "../visual_style.h"
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum { CR_SCENE_MAX_COMMANDS = 8192, CR_SCENE_MAX_KEYS = RMESH_MAX_VERTS + 2048 };
#define CR_SCENE_SOURCE_WIDTH 328.0f
#define CR_SCENE_SOURCE_HEIGHT 181.0f
#define CR_SCENE_ARROW_WIDTH CR_STYLE_ARROW_WIDTH
#define CR_SCENE_ENTRY_END (-1.4f)
#define CR_SCENE_ENTRY_FADE .40f
#define CR_SCENE_ENTRY_ROAD_REACH .85f
#define CR_SCENE_EXIT_ROAD_REACH (.20f + .30f)

typedef enum {
    CR_SCENE_TRIANGLE,
    CR_SCENE_DIRECTION_FADE,
    CR_SCENE_BEGIN_OUTLINE,
    CR_SCENE_END_MASK
} cr_scene_op_t;
typedef struct {
    cr_scene_op_t op;
    float v[12];
} cr_scene_command_t;
typedef struct {
    cr_scene_command_t commands[CR_SCENE_MAX_COMMANDS];
    unsigned count;
    bool overflow;
} cr_scene_display_list_t;
/* Prepared CPU geometry and scratch; no GL or animation clock. */
typedef struct {
    route_path_t path;
    route_mesh_t mesh;
    float camera_x, camera_y, route_elevation;
    float entry_road_reach, exit_road_reach;
    int framing_ok;
    float frame_bounds[4];
    float points[CR_SCENE_MAX_KEYS][3];
    int point_count;
    uint32_t scene_mesh_hash;
    cr_scene_display_list_t *list;
    float projection[16];
    bool failed;
} cr_scene_builder_t;

static inline void cr_scene_emit(cr_scene_builder_t *b, cr_scene_op_t op, const float *v, unsigned n) {
    if (b->list->count == CR_SCENE_MAX_COMMANDS) {
        b->list->overflow = true;
        return;
    }
    cr_scene_command_t *command = &b->list->commands[b->list->count++];
    command->op = op;
    if (n)
        memcpy(command->v, v, n * sizeof(float));
}
static inline void cr_scene_builder_reset(cr_scene_builder_t *b, cr_scene_display_list_t *output,
                                          const float camera[16]) {
    memset(b, 0, sizeof(*b));
    b->list = output;
    output->count = 0;
    output->overflow = false;
    memcpy(b->projection, camera, sizeof(b->projection));
}
static inline void cr_scene_update_mesh_hash(cr_scene_builder_t *b) {
    const unsigned char *bytes = (const unsigned char *)b->mesh.verts;
    b->scene_mesh_hash = 2166136261u;
    for (size_t i = 0; i < (size_t)b->mesh.vert_count * 6 * sizeof(float); ++i)
        b->scene_mesh_hash = (b->scene_mesh_hash ^ bytes[i]) * 16777619u;
}
void cr_scene_key_point(cr_scene_builder_t *b, float x, float h, float y);
void cr_scene_frame(cr_scene_builder_t *b, float arrow_x);
const char *cr_scene_compile_psf(cr_scene_builder_t *b, const cr_stock_psf_scene_t *map);
void cr_scene_compile_road(cr_scene_builder_t *b, const maneuver_state_t *maneuver, unsigned road_class);
#endif
