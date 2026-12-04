#include "stock_runtime.h"
#include "visual_style.h"
#include "stock_original.h"
#include "../common/async_log.h"
#include <math.h>
#include <string.h>
#ifdef PLATFORM_QNX
#include <EGL/egl.h>
#else
#include <dlfcn.h>
#endif
static cr_stock_specular_t *arrow;
static cr_stock_texture_t *road;
static cr_stock_specular_properties_t arrow_properties;
static cr_stock_road_properties_t road_properties;
static float unit_scale, native_mvp[16], native_view[16], native_normal[16], route_rgb[3];
enum { CARPLAY_URBAN_ROAD_CLASS = 4 };
static uint32_t road_color, border_color;
static int camera_ready;
static float batch[CR_STOCK_SPECULAR_BATCH_VERTICES * 6];
static float colors[CR_STOCK_SPECULAR_BATCH_VERTICES / 3 * 4];
int cr_stock_runtime_init(void) {
    cr_stock_program_binary_fn loader;
#ifdef PLATFORM_QNX
    loader = (cr_stock_program_binary_fn)eglGetProcAddress("glProgramBinaryOES");
    if (!loader) {
        loader = (cr_stock_program_binary_fn)eglGetProcAddress("glProgramBinary");
    }
#else
    loader = (cr_stock_program_binary_fn)dlsym(RTLD_DEFAULT, "glProgramBinary");
    if (!loader) {
        loader = (cr_stock_program_binary_fn)dlsym(RTLD_DEFAULT, "glProgramBinaryOES");
    }
#endif
    return cr_stock_runtime_init_programs(loader);
}
int cr_stock_runtime_init_programs(cr_stock_program_binary_fn loader) {
    const cr_stock_kdk_t *doc = cr_stock_original_kdk();
    cr_stock_material_t material;
    const cr_stock_kdk_entry_t *width, *color, *fill_color, *map_color, *asphalt, *border;
    size_t i;
    if (arrow || road) {
        return 0;
    }
    if (!loader || !doc || !cr_stock_original_exitview()) {
        goto fail;
    }
    width = cr_stock_kdk_find(doc, "ArrowLineWidth");
    color = cr_stock_kdk_find(doc, "RecommendedArrowColor");
    fill_color = cr_stock_kdk_find(doc, "RecommendedArrowFillColor");
    map_color = cr_stock_kdk_find(doc, "UseRouteColorFromMapConfig");
    asphalt = cr_stock_kdk_find(doc, "RoadColor");
    border = cr_stock_kdk_find(doc, "BorderMarkingColor");
    if (!width || width->type != CR_STOCK_SIZE || width->count != 1 || width->numbers[0] <= 0 ||
        !color || color->type != CR_STOCK_COLOR || color->count != 1 || !fill_color ||
        fill_color->type != CR_STOCK_COLOR || fill_color->count != 1 ||
        fill_color->colors[0] != color->colors[0] || !map_color ||
        map_color->type != CR_STOCK_BOOL || map_color->count != 1 || map_color->numbers[0] != 0 ||
        !asphalt || asphalt->type != CR_STOCK_COLOR_ARRAY ||
        asphalt->count != CR_STOCK_KDK_ROAD_CLASSES || !border ||
        border->type != CR_STOCK_COLOR_ARRAY || border->count != CR_STOCK_KDK_ROAD_CLASSES ||
        !cr_stock_specular_properties_from_kdk(doc, &arrow_properties) ||
        !cr_stock_road_properties_from_kdk(doc, &road_properties)) {
        goto fail;
    }
    unit_scale = cr_stock_original_units();
    /* CarPlay angles carry no map road class: fixed urban presentation policy. */
    road_color = asphalt->colors[CARPLAY_URBAN_ROAD_CLASS];
    border_color = border->colors[CARPLAY_URBAN_ROAD_CLASS];
    for (i = 0; i < 3; ++i) {
        route_rgb[i] = ((color->colors[0] >> (16 - 8 * i)) & 255) / 255.0f;
    }
    if (!cr_stock_original_specular(&material)) {
        goto fail;
    }
    arrow = cr_stock_specular_create(&material, loader);
    cr_stock_material_free(&material);
    if (!arrow || !cr_stock_original_texture(&material)) {
        goto fail;
    }
    road = cr_stock_texture_create(&material, loader);
    cr_stock_material_free(&material);
    if (!road) {
        goto fail;
    }
    cp_log_puts("stock-runtime: original XML, ColorSpecular and TextureFadeoutLighting active\n");
    return 1;
fail:
    cr_stock_runtime_shutdown();
    cp_log_puts(
        "stock-runtime: original resources/programs unavailable; renderer initialization failed\n");
    return 0;
}
void cr_stock_runtime_shutdown(void) {
    cr_stock_specular_destroy(arrow);
    arrow = NULL;
    cr_stock_texture_destroy(road);
    road = NULL;
    camera_ready = 0;
    cr_stock_original_shutdown();
}
GLuint cr_stock_runtime_arrow_program(void) {
    return cr_stock_specular_program(arrow);
}
int cr_stock_runtime_camera(const float clip[16], const float view[16]) {
    camera_ready =
        cr_stock_runtime_matrices(clip, view, unit_scale, native_mvp, native_view, native_normal);
    return camera_ready;
}
int cr_stock_runtime_arrow(const float *v, const float *coverage, size_t count, int active, float r,
                           float g, float b, float alpha) {
    const unsigned char dummy[3] = {0, 0, 0};
    cr_stock_specular_uniforms_t u;
    size_t i, j;
    if (!camera_ready || !v || !count || count > CR_STOCK_SPECULAR_BATCH_VERTICES || count % 3 ||
        !isfinite(alpha) ||
        !cr_stock_specular_prepare(&arrow_properties, native_view, native_normal, native_mvp, dummy,
                                   &u)) {
        return 0;
    }
    for (i = 0; i < count; ++i) {
        batch[i * 6] = v[i * 6] * unit_scale;
        batch[i * 6 + 1] = v[i * 6 + 2] * unit_scale;
        batch[i * 6 + 2] = v[i * 6 + 1] * unit_scale;
        batch[i * 6 + 3] = v[i * 6 + 3];
        batch[i * 6 + 4] = v[i * 6 + 5];
        batch[i * 6 + 5] = v[i * 6 + 4];
    }
    for (i = 0; i < count / 3; ++i) {
        for (j = 0; j < 3; ++j) {
            const float source[3] = {r, g, b};
            colors[i * 4 + j] = active ? route_rgb[j] : source[j];
        }
        colors[i * 4 + 3] =
            alpha *
            (coverage ? (coverage[3 * i] + coverage[3 * i + 1] + coverage[3 * i + 2]) / 3 : 1);
    }
    return cr_stock_specular_draw_triangles(arrow, batch, count, colors, &u);
}
int cr_stock_runtime_road(GLuint texture, float hw, float hh) {
    float v[18] = {-hw, -hh, 0, hw, -hh, 0, hw, hh, 0, -hw, -hh, 0, hw, hh, 0, -hw, hh, 0};
    size_t i;
    if (!camera_ready) {
        return 0;
    }
    for (i = 0; i < 18; ++i) {
        v[i] *= unit_scale;
    }
    return cr_stock_texture_draw(road, texture, v, &road_properties, native_mvp);
}
uint32_t cr_stock_runtime_road_color(int border) {
    return border ? border_color : road_color;
}

int cr_stock_runtime_native_arrow(const cr_stock_kdk_arrow_t *mesh,
                                  const cr_stock_specular_uniforms_t *u) {
    return cr_stock_specular_draw_arrow(arrow, mesh, u);
}
int cr_stock_runtime_native_road(GLuint texture, const float positions[18], const float uv[12],
                                 const cr_stock_road_properties_t *properties,
                                 const float mvp[16]) {
    return cr_stock_texture_draw_quad(road, texture, positions, uv, properties, mvp);
}

int cr_stock_runtime_native_road_mesh(GLuint texture, const float *positions, const float *uv,
                                      unsigned vertices, const unsigned short *indices,
                                      unsigned index_count, const cr_stock_road_properties_t *p,
                                      const float mvp[16]) {
    return cr_stock_texture_draw_mesh(road, texture, positions, uv, vertices, indices, index_count,
                                      p, mvp);
}
