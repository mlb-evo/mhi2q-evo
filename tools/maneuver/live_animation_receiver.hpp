#ifndef CR_LIVE_ANIMATION_RECEIVER_HPP
#define CR_LIVE_ANIMATION_RECEIVER_HPP
#include "../../src/maneuver_render/maneuver.h"
#include <cstdio>
#include "../../src/maneuver_render/stock_psf_scene.h"
namespace replay {
struct Result {
    unsigned route_vertices, road_triangles, arrival_draws;
    bool failed;
    int arrival_direction;
    float camera_x, camera_y, camera_yaw;
    float min_x, max_x, min_z, max_z;
};
void begin_frame(float step);
Result end_frame();
void set_scenes(const maneuver_state_t *current, const maneuver_state_t *next,
                const cr_stock_psf_scene_t *current_map = nullptr,
                const cr_stock_psf_scene_t *next_map = nullptr);
void prepare_scenes();
bool uses_map(unsigned slot);
const route_path_t *current_route();
void shutdown();
void commit(const maneuver_state_t *next);
void write_frame(FILE *output, const char *stage, double time, bool comma);
} // namespace replay
#endif
