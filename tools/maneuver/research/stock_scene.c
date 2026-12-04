#include "stock_scene.h"
#include <limits.h>
#include <stdlib.h>
struct cr_stock_scene {
    cr_stock_road_t *road;
    cr_stock_specular_t *arrow;
};
cr_stock_scene_t *cr_stock_scene_create(const char *root, cr_stock_program_binary_fn loader) {
    cr_stock_material_t material;
    cr_stock_scene_t *scene;
    if (!root || !loader) {
        return NULL;
    }
    scene = calloc(1, sizeof(*scene));
    if (!scene) {
        return NULL;
    }
    if (!cr_stock_road_material_load(root, &material)) {
        goto fail;
    }
    scene->road = cr_stock_road_create(&material, loader);
    cr_stock_material_free(&material);
    if (!scene->road || !cr_stock_material_load(root, &material)) {
        goto fail;
    }
    scene->arrow = cr_stock_specular_create(&material, loader);
    cr_stock_material_free(&material);
    if (!scene->arrow) {
        goto fail;
    }
    return scene;
fail:
    cr_stock_scene_destroy(scene);
    return NULL;
}
void cr_stock_scene_destroy(cr_stock_scene_t *scene) {
    if (scene) {
        cr_stock_road_destroy(scene->road);
        cr_stock_specular_destroy(scene->arrow);
        free(scene);
    }
}
int cr_stock_scene_draw(cr_stock_scene_t *scene, const cr_stock_scene_frame_t *frame) {
    if (!scene || !frame || !frame->width || !frame->height || frame->width > INT_MAX ||
        frame->height > INT_MAX || !frame->road.count || !frame->arrow.vertex_count ||
        glGetError() != GL_NO_ERROR) {
        return 0;
    }
    glViewport(0, 0, (GLsizei)frame->width, (GLsizei)frame->height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
#ifdef PLATFORM_MACOS
    glDepthRange(0, 1);
#else
    glDepthRangef(0, 1);
#endif
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (glGetError() != GL_NO_ERROR ||
        !cr_stock_road_draw(scene->road, &frame->road, &frame->road_properties,
                            frame->camera.view_projection)) {
        return 0;
    }
    return cr_stock_specular_draw_arrow(scene->arrow, &frame->arrow, &frame->arrow_uniforms);
}
