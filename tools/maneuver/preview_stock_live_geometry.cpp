/* CPU geometry comparison only. stdout is SVG, not diagnostic logging.
 * Both columns use the new live geometry; only the camera differs. */
#include "../../src/maneuver_render/scene/scene.h"
#include "../../src/maneuver_render/render.h"
#include "../../src/maneuver_render/stock_kdk_camera.h"
#include "../../src/maneuver_render/stock_original.h"
#include "../../src/maneuver_render/stock_route_geometry.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
namespace {
float projection[16], tx, ty, rc, rs;
struct Triangle {
    float xy[6], depth;
    unsigned color;
};
std::vector<Triangle> faces;
void triangle(const float *positions, unsigned stride, unsigned color) {
    Triangle t = {};
    t.color = color;
    for (unsigned i = 0; i < 3; ++i) {
        const float *v = positions + i * stride;
        float x = tx + rc * v[0] - rs * v[2], z = ty + rs * v[0] + rc * v[2];
        float w = projection[3] * x + projection[7] * v[1] + projection[11] * z + projection[15];
        if (w <= 0) {
            return;
        }
        t.xy[2 * i] =
            164 *
            (1 +
             (projection[0] * x + projection[4] * v[1] + projection[8] * z + projection[12]) / w);
        t.xy[2 * i + 1] =
            90.5f *
            (1 -
             (projection[1] * x + projection[5] * v[1] + projection[9] * z + projection[13]) / w);
        t.depth += w;
    }
    faces.push_back(t);
}
void flush(bool edges) {
    std::stable_sort(faces.begin(), faces.end(),
                     [](const Triangle &a, const Triangle &b) { return a.depth > b.depth; });
    for (const Triangle &t : faces) {
        std::printf("<polygon points='%g,%g %g,%g %g,%g' fill='#%06x' stroke='%s' "
                    "stroke-opacity='.16' stroke-width='.2'/>\n",
                    t.xy[0], t.xy[1], t.xy[2], t.xy[3], t.xy[4], t.xy[5], t.color,
                    edges ? "#000000" : "none");
    }
    faces.clear();
}
void previous_camera(float *out) {
    // Exact pre-replacement camera policy from 57dbb419; comparison reference.
    const float eye[] = {0, .95f, -1.4f}, target[] = {0, -.5f, .25f};
    float fy = target[1] - eye[1], fz = target[2] - eye[2], length = std::sqrt(fy * fy + fz * fz);
    fy /= length;
    fz /= length;
    float v[16] = {1,
                   0,
                   0,
                   0,
                   0,
                   fz,
                   -fy,
                   0,
                   0,
                   -fy,
                   -fz,
                   0,
                   0,
                   -fz * eye[1] + fy * eye[2],
                   fy * eye[1] + fz * eye[2],
                   1};
    float f = 1 / std::tan(40 * .017453292519943295f * .5f);
    float p[16] = {f / (328.f / 181), 0,  0, 0, 0,          f, 0, 0, 0, 0,
                   -20.1f / 19.9f,    -1, 0, 0, -4 / 19.9f, 0};
    for (unsigned c = 0; c < 4; ++c) {
        for (unsigned r = 0; r < 4; ++r) {
            out[4 * c + r] = 0;
            for (unsigned k = 0; k < 4; ++k) {
                out[4 * c + r] += p[4 * k + r] * v[4 * c + k];
            }
        }
    }
}
} // namespace
extern "C" {
int cp_log_printf(const char *format, ...) {
    (void)format;
    return 0;
}
int cp_log_puts(const char *text) {
    (void)text;
    return 0;
}
void render_push_mask_transform(float x, float y, float c, float s) {
    tx = x;
    ty = y;
    rc = c;
    rs = s;
}
void render_pop_mask_transform(void) {
    tx = ty = rs = 0;
    rc = 1;
}
void render_set_mask_entry_fade(float, float) {}
void render_set_mask_direction_fade(float, float, float, float, float) {}
void render_begin_outline_mask(void) {}
void render_end_outline_mask(void) {}
void render_stock_road_triangles(const float *xy, unsigned vertices, const float rgba[4]) {
    unsigned color = (unsigned(rgba[0] * 255 + .5f) << 16) | (unsigned(rgba[1] * 255 + .5f) << 8) |
                     unsigned(rgba[2] * 255 + .5f);
    for (unsigned i = 0; i < vertices; i += 3) {
        float v[] = {xy[2 * i],     0, xy[2 * i + 1], xy[2 * i + 2], 0, xy[2 * i + 3],
                     xy[2 * i + 4], 0, xy[2 * i + 5]};
        triangle(v, 3, color);
    }
}
}
int main() {
    const int icons[] = {ICON_APPROACH,   ICON_TURN,  ICON_TURN,
                         ICON_ROUNDABOUT, ICON_UTURN, ICON_ARRIVED};
    const float angles[] = {0, 90, 179, 96.5f, 180, 0};
    const char *names[] = {"Straight",        "Right 90",
                           "Near return 179", "Roundabout 96.5",
                           "U-turn",          "Arrival layout proxy (live uses bitmap)"};
    const cr_stock_kdk_entry_t *color =
        cr_stock_kdk_find(cr_stock_original_kdk(), "RecommendedArrowColor");
    assert(color);
    cr_scene_t *scene = cr_scene_create();
    assert(scene);
    static route_mesh_t mesh;
    std::puts("<svg xmlns='http://www.w3.org/2000/svg' width='700' height='1350' viewBox='0 0 700 "
              "1350'><rect width='700' height='1350' fill='#16191e'/><g fill='#eeeeee' "
              "font-family='sans-serif' font-size='12'><text x='20' y='22'>New live geometry: CPU "
              "projection, no original GPU shading</text><text x='20' y='44'>Previous "
              "camera</text><text x='370' y='44'>Original XML camera</text></g><defs><clipPath "
              "id='panel'><rect width='328' height='181'/></clipPath></defs>");
    for (unsigned row = 0; row < 6; ++row) {
        for (unsigned column = 0; column < 2; ++column) {
            cr_scene_view_t view = {};
            float camera[16];
            if (column) {
                assert(cr_stock_kdk_camera_pose(cr_stock_original_kdk(), cr_stock_original_units(),
                                                328.f / 181, 0, 0, 0, 0, view.projection, camera));
            } else {
                previous_camera(view.projection);
            }
            for (unsigned c = 0; c < 4; ++c) {
                view.projection[4 * c + 1] -= .25f * view.projection[4 * c + 3];
            }
            cr_scene_input_t input = {};
            input.generation = 1 + row * 2 + column;
            input.maneuver.icon = icons[row];
            input.maneuver.exit_angle = angles[row];
            input.maneuver.direction = -1;
            input.maneuver.bap_geometry = 1;
            assert(cr_scene_prepare(scene, &input, &view));
            std::memcpy(projection, view.projection, sizeof(projection));
            std::printf(
                "<g transform='translate(%u,%u)'><text y='14' fill='#eeeeee' "
                "font-family='sans-serif' font-size='12'>%s</text><g transform='translate(0,22)' "
                "clip-path='url(#panel)'><rect width='328' height='181' fill='#252930'/>\n",
                20 + column * 350, 60 + row * 210, names[row]);
            cr_scene_paint(scene, 0, 0, 1, 0);
            flush(false);
            route_path_t path = *cr_scene_route(scene);
            assert(cr_stock_route_mesh(&path, &mesh, cr_stock_route_base_y(),
                                       cr_stock_route_top_y(), 0, 1, 1, 1, 1, 0, 0, -1));
            for (int i = 0; i < mesh.vert_count; i += 3) {
                triangle(mesh.verts + i * 6, 6, color->colors[0]);
            }
            flush(true);
            std::puts("<rect x='59' y='27' width='210' height='153' fill='none' stroke='#dddddd' "
                      "stroke-opacity='.25'/></g></g>");
        }
    }
    std::puts("</svg>");
    cr_scene_destroy(scene);
    cr_stock_original_shutdown();
    return 0;
}
