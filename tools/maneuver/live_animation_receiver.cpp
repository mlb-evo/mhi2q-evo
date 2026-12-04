/* Host CPU receivers for the real maneuver animation engine. No GL emulation.
 * JSON output is a flat-color geometry projection, not original shading. */
#include "live_animation_receiver.hpp"
#include "../../src/maneuver_render/render.h"
#include "../../src/maneuver_render/scene/scene.h"
#include "../../src/maneuver_render/stock_original.h"
#include "../../src/maneuver_render/stock_kdk_camera.h"
#include "../../src/maneuver_render/stock_runtime_math.h"
extern "C" {
#include "../../src/common/async_log.h"
}
#include <algorithm>
#include <cstdarg>
#include <cassert>
#include <cmath>
#include <vector>
namespace {
struct World {
    float p[9], color[4];
};
struct Face {
    float xy[6], depth, alpha;
    unsigned color;
    bool route;
};
struct Artwork {
    cr_rect_t rect;
    float alpha;
    int kind;
};
std::vector<Artwork> artworks;
struct Vertex {
    float p[3], normal[3], coverage;
};
std::vector<World> roads[2];
std::vector<Face> frame;
std::vector<Vertex> batch;
const maneuver_state_t *current_state, *next_state;
cr_scene_t *scenes[2];
cr_stock_psf_scene_t maps[2];
replay::Result result = {};
float cam_x, cam_y, cam_yaw, alpha = 1, step = 1;
cr_stock_camera_pose_t camera_pose;
double frame_clock_ms;
float transform_x, transform_y, transform_c = 1, transform_s;
float next_x, next_y, next_c, next_s;
float clip[16], view[16];
float fade[5];
unsigned selected, depth;
bool dirty = true;
char last_error[1024];
cr_scene_t *scene(const maneuver_state_t *state) {
    return state == current_state ? scenes[0] : state == next_state ? scenes[1] : nullptr;
}
void source_route(void *, const maneuver_state_t *state, route_path_t *path) {
    const route_path_t *source = cr_scene_route(scene(state));
    assert(source);
    *path = *source;
}
void source_paint(void *, const maneuver_state_t *state, float x, float y, float c, float s) {
    if (state == next_state) {
        next_x = x;
        next_y = y;
        next_c = c;
        next_s = s;
    }
    cr_scene_paint(scene(state), x, y, c, s);
}
int source_handles(void *, const maneuver_state_t *state) {
    return cr_scene_route(scene(state)) != nullptr;
}
float source_reach(void *, const maneuver_state_t *state, int entrance) {
    const cr_scene_info_t *info = cr_scene_info(scene(state));
    assert(info);
    return entrance ? info->entry_road_reach : info->exit_road_reach;
}
float source_elevation(void *, const maneuver_state_t *state) {
    const cr_scene_info_t *info = cr_scene_info(scene(state));
    assert(info);
    return info->route_elevation;
}
float clamp(float x) {
    return std::fmax(0.f, std::fmin(1.f, x));
}
void matrix() {
    float native[16], normal[16], native_view[16];
    if (!cr_stock_camera_pose_matrices(cr_stock_original_kdk(), &camera_pose,
                                       cr_stock_original_units(), 328.f / 181, 0, clip, view)) {
        result.failed = true;
        cp_log_printf("camera matrix failed eye=%.9g,%.9g,%.9g target=%.9g,%.9g,%.9g scale=%.9g\n",
                      (double)camera_pose.eye[0], (double)camera_pose.eye[1],
                      (double)camera_pose.eye[2], (double)camera_pose.target[0],
                      (double)camera_pose.target[1], (double)camera_pose.target[2],
                      (double)camera_pose.scale);
        return;
    }
    for (unsigned col = 0; col < 4; ++col) {
        clip[4 * col + 1] -= .25f * clip[4 * col + 3];
    }
    assert(cr_stock_runtime_matrices(clip, view, cr_stock_original_units(), native, native_view,
                                     normal));
}
void face(const float *p, unsigned stride, const float *rgb, float opacity, bool route) {
    if (opacity <= .001f) {
        return;
    }
    Face f = {};
    f.alpha = opacity;
    f.route = route;
    f.color = (unsigned(clamp(rgb[0]) * 255 + .5f) << 16) |
              (unsigned(clamp(rgb[1]) * 255 + .5f) << 8) | unsigned(clamp(rgb[2]) * 255 + .5f);
    for (unsigned i = 0; i < 3; ++i) {
        const float *v = p + i * stride;
        float w = clip[3] * v[0] + clip[7] * v[1] + clip[11] * v[2] + clip[15];
        if (w <= 1e-5f) {
            return;
        }
        f.depth += w;
        f.xy[2 * i] = 164 * (1 + (clip[0] * v[0] + clip[4] * v[1] + clip[8] * v[2] + clip[12]) / w);
        f.xy[2 * i + 1] =
            90.5f * (1 - (clip[1] * v[0] + clip[5] * v[1] + clip[9] * v[2] + clip[13]) / w);
        assert(std::isfinite(f.xy[2 * i]) && std::isfinite(f.xy[2 * i + 1]));
    }
    if (std::max({f.xy[0], f.xy[2], f.xy[4]}) < 0 || std::min({f.xy[0], f.xy[2], f.xy[4]}) > 328 ||
        std::max({f.xy[1], f.xy[3], f.xy[5]}) < 0 || std::min({f.xy[1], f.xy[3], f.xy[5]}) > 181) {
        return;
    }
    frame.push_back(f);
}
} // namespace
namespace replay {
void commit(const maneuver_state_t *next) {
    float before[16], after[16], scratch[16];
    const float units = cr_stock_original_units();
    assert(cr_stock_camera_pose_matrices(cr_stock_original_kdk(), &camera_pose, units, 328.f / 181,
                                         0, before, scratch));
    maneuver_commit_pushed_state(next);
    assert(cr_stock_camera_pose_matrices(cr_stock_original_kdk(), &camera_pose, units, 328.f / 181,
                                         0, after, scratch));
    /* Independent landmark projection across the actual scene-coordinate switch.
     * Neither the camera clock nor a render frame advances at commit. */
    const float landmarks[][3] = {{0, 0, 0}, {.17f, .02f, .3f}, {-.25f, .04f, -.1f}};
    for (const auto &p : landmarks) {
        const float world[3] = {next_x + next_c * p[0] - next_s * p[2], p[1],
                                next_y + next_s * p[0] + next_c * p[2]};
        for (unsigned row = 0; row < 4; ++row) {
            float a = before[12 + row], b = after[12 + row];
            for (unsigned col = 0; col < 3; ++col) {
                a += before[4 * col + row] * world[col];
                b += after[4 * col + row] * p[col];
            }
            assert(std::fabs(a - b) < .0001f);
        }
    }
}
void begin_frame(float frames) {
    assert(frames > 0);
    result = {};
    result.min_x = result.min_z = INFINITY;
    result.max_x = result.max_z = -INFINITY;
    last_error[0] = 0;
    frame.clear();
    artworks.clear();
    batch.clear();
    step = frames;
    frame_clock_ms += frames * 1000. / 30;
}
Result end_frame() {
    assert(depth == 0);
    result.camera_x = cam_x;
    result.camera_y = cam_y;
    result.camera_yaw = cam_yaw;
    assert(std::isfinite(cam_x) && std::isfinite(cam_y) && std::isfinite(cam_yaw));
    return result;
}
void set_scenes(const maneuver_state_t *current, const maneuver_state_t *next,
                const cr_stock_psf_scene_t *current_map, const cr_stock_psf_scene_t *next_map) {
    maps[0] = current_map ? *current_map : cr_stock_psf_scene_t{};
    maps[1] = next_map ? *next_map : cr_stock_psf_scene_t{};
    current_state = current;
    next_state = next;
    if ((current && current->icon == ICON_ARRIVED) || (next && next->icon == ICON_ARRIVED)) {
        // Bitmap handoffs switch untransformed scenes; landmark continuity
        // still checks the identity switch against the actual committed camera.
        next_x = next_y = next_s = 0;
        next_c = 1;
    }
    if (!scenes[0]) {
        scenes[0] = cr_scene_create();
        scenes[1] = cr_scene_create();
        assert(scenes[0] && scenes[1]);
    }
    maneuver_scene_provider_t provider = {};
    cr_scene_configure_provider(&provider);
    provider.build_route = source_route;
    provider.paint_masks = source_paint;
    provider.handles = source_handles;
    provider.elevation = source_elevation;
    provider.road_reach = source_reach;
    maneuver_set_scene_provider(&provider);
    prepare_scenes();
}
void prepare_scenes() {
    cr_scene_view_t scene_view = {};
    float v[16];
    scene_view.compact = 1;
    assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), cr_stock_original_units(), 328.f / 181,
                                    0, 0, 0, 0, scene_view.projection, v));
    for (unsigned c = 0; c < 4; ++c) {
        scene_view.projection[4 * c + 1] -= .25f * scene_view.projection[4 * c + 3];
    }
    for (unsigned i = 0; i < 2; ++i) {
        const maneuver_state_t *state = i ? next_state : current_state;
        if (state) {
            cr_scene_input_t input = {};
            input.maneuver = *state;
            input.generation = i + 1;
            if (maps[i].key) {
                input.route_generation = maps[i].route_generation;
                input.maneuver_generation = maps[i].maneuver_generation;
                input.map = maps + i;
            }
            assert(cr_scene_prepare(scenes[i], &input, &scene_view));
        }
    }
}
bool uses_map(unsigned slot) {
    assert(slot < 2);
    return cr_scene_route(scenes[slot]) && cr_scene_info(scenes[slot])->kind == CR_SCENE_PSF;
}
const route_path_t *current_route() {
    return cr_scene_route(scenes[0]);
}
void shutdown() {
    maneuver_set_scene_provider(nullptr);
    cr_scene_destroy(scenes[0]);
    cr_scene_destroy(scenes[1]);
    scenes[0] = scenes[1] = nullptr;
    cr_stock_original_shutdown();
}
void write_frame(FILE *output, const char *stage, double time, bool comma) {
    std::fprintf(output,
                 "%s{\"stage\":\"%s\",\"time\":%.3f,\"icons\":[%d,%d],\"side\":%d,\"camera\":[%.4f,"
                 "%.4f,%.4f],\"arrivals\":%u,\"triangles\":[",
                 comma ? ",\n" : "", stage, time, current_state->icon,
                 next_state ? next_state->icon : 0, current_state->driving_side, cam_x, cam_y,
                 cam_yaw, result.arrival_draws);
    std::stable_sort(frame.begin(), frame.end(), [](const Face &a, const Face &b) {
        return a.route != b.route ? !a.route : a.route && a.depth > b.depth;
    });
    for (size_t i = 0; i < frame.size(); ++i) {
        const Face &f = frame[i];
        std::fprintf(output, "%s[%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%u,%.3f]", i ? "," : "", f.xy[0],
                     f.xy[1], f.xy[2], f.xy[3], f.xy[4], f.xy[5], f.color, f.alpha);
    }
    std::fputs("],\"artwork\":[", output);
    for (size_t i = 0; i < artworks.size(); ++i) {
        const Artwork &f = artworks[i];
        std::fprintf(output, "%s[%.1f,%.1f,%.3f,%d]", i ? "," : "", f.rect.x, f.rect.y, f.alpha,
                     f.kind);
    }
    std::fprintf(output, "],\"error\":\"%s\"}", last_error);
}
} // namespace replay
extern "C" {
int cp_log_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    int count = std::vsnprintf(last_error, sizeof(last_error), format, args);
    va_end(args);
    for (char *p = last_error; *p; ++p) {
        if (*p == '\n' || *p == '\r' || *p == '"' || *p == '\\') {
            *p = ' ';
        }
    }
    return count;
}
int cp_log_puts(const char *text) {
    (void)text;
    return 0;
}
void render_geometry_failed(void) {
    result.failed = true;
}
void render_invalidate_masks(void) {
    dirty = true;
}
int render_masks_dirty(void) {
    return dirty;
}
void render_select_road_fbo(int slot) {
    assert(slot == 0 || slot == 1);
    selected = slot;
}
void render_begin_outline_mask(void) {
    roads[selected].clear();
}
void render_end_outline_mask(void) {}
void render_push_mask_transform(float x, float y, float c, float s) {
    assert(depth++ == 0);
    transform_x = x;
    transform_y = y;
    transform_c = c;
    transform_s = s;
}
void render_pop_mask_transform(void) {
    assert(depth-- == 1);
    transform_x = transform_y = transform_s = 0;
    transform_c = 1;
}
void render_set_mask_entry_fade(float start, float span) {
    fade[0] = 0;
    fade[1] = start;
    fade[2] = 0;
    fade[3] = 1;
    fade[4] = span;
}
void render_set_mask_direction_fade(float x, float y, float dx, float dy, float span) {
    fade[0] = x;
    fade[1] = y;
    fade[2] = dx;
    fade[3] = dy;
    fade[4] = span;
}
void render_stock_road_triangles(const float *xy, unsigned count, const float rgba[4]) {
    assert(count % 3 == 0);
    for (unsigned i = 0; i < count; i += 3) {
        World t = {};
        float coverage = 0;
        for (unsigned k = 0; k < 3; ++k) {
            float x = xy[2 * (i + k)], y = xy[2 * (i + k) + 1];
            assert(std::isfinite(x) && std::isfinite(y));
            t.p[3 * k] = transform_x + transform_c * x - transform_s * y;
            t.p[3 * k + 2] = transform_y + transform_s * x + transform_c * y;
            coverage += fade[4] > 0
                            ? clamp(((x - fade[0]) * fade[2] + (y - fade[1]) * fade[3]) / fade[4])
                            : 1;
        }
        std::copy(rgba, rgba + 4, t.color);
        t.color[3] *= coverage / 3;
        roads[selected].push_back(t);
    }
}
void render_set_camera_pose(const cr_stock_camera_pose_t *pose) {
    assert(pose);
    camera_pose = *pose;
    cam_x = pose->target[0] / cr_stock_original_units();
    cam_y = pose->target[1] / cr_stock_original_units();
    cam_yaw = std::atan2(pose->eye[0] - pose->target[0], pose->target[1] - pose->eye[1]);
}
uint32_t render_clock_ms(void) {
    return (uint32_t)std::fmod(std::floor(frame_clock_ms + .5), 4294967296.);
}
void render_sync_camera(void) {
    matrix();
}
void render_composite(void) {
    matrix();
    for (const World &t : roads[selected]) {
        face(t.p, 3, t.color, t.color[3] * alpha, false);
        ++result.road_triangles;
    }
    dirty = false;
}
void render_reset_depth(void) {}
void render_set_global_alpha(float value) {
    assert(std::isfinite(value) && value >= 0 && value <= 1);
    alpha = value;
}
float render_get_global_alpha(void) {
    return alpha;
}
void render_sprite_arrival(int direction) {
    const cr_stock_arrival_resource_t *r = cr_stock_original_arrival(direction);
    cr_rect_t rect = {(float)r->x, (float)r->y, (float)r->width, (float)r->height};
    assert(rect.x == 59 && rect.y == 27 && rect.w == 210 && rect.h == 153);
    artworks.push_back({rect, alpha, direction < 0 ? 1 : direction > 0 ? 2 : 0});
    ++result.arrival_draws;
    result.arrival_direction = direction;
}

void render_set_material(render_material_t) {}
void render_thick_line(float, float, float, float, float, float, float, float, float) {}
void render_disc(float, float, float, int, float, float, float, float) {}

void vb_reset(void) {
    batch.clear();
}
void vb_route_coverage_v(float x, float y, float z, float nx, float ny, float nz, float coverage) {
    Vertex v = {{x, y, z}, {nx, ny, nz}, coverage};
    for (float value : v.p) {
        assert(std::isfinite(value));
    }
    float normal = nx * nx + ny * ny + nz * nz;
    assert(std::fabs(normal - 1) < 1e-4f && coverage >= 0 && coverage <= 1);
    result.min_x = std::fmin(result.min_x, x);
    result.max_x = std::fmax(result.max_x, x);
    result.min_z = std::fmin(result.min_z, z);
    result.max_z = std::fmax(result.max_z, z);
    batch.push_back(v);
    ++result.route_vertices;
}
void vb_flush(float, float, float, float opacity) {
    assert(batch.size() % 3 == 0);
    matrix();
    const auto *color = cr_stock_kdk_find(cr_stock_original_kdk(), "RecommendedArrowColor");
    assert(color);
    for (size_t i = 0; i < batch.size(); i += 3) {
        float p[9], rgb[3], coverage = 0;
        for (unsigned k = 0; k < 3; ++k) {
            std::copy(batch[i + k].p, batch[i + k].p + 3, p + 3 * k);
            coverage += batch[i + k].coverage / 3;
        }
        for (unsigned k = 0; k < 3; ++k) {
            rgb[k] = ((color->colors[0] >> (16 - 8 * k)) & 255) / 255.f;
        }
        face(p, 3, rgb, opacity * alpha * coverage, true);
    }
}
}
