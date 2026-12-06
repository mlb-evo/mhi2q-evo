#include "stock_exit_road_scene.h"
#include <float.h>
#include <math.h>
#include <string.h>
static int scalar(const cr_stock_kdk_t *doc, const char *name, float *out) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!e || e->type != CR_STOCK_SIZE || e->count != 1 || !isfinite(e->numbers[0])) {
        return 0;
    }
    *out = e->numbers[0];
    return 1;
}
/* The body as the arrow mesh compiler takes it. A branch starts at the prefix
 * end frame, so the shared join point may come back from the branch transform
 * a few binary32 ulps off. Such a point is the same sample; a sub-ulp segment
 * across the lane would read as a right-angle turn. */
static void arrow_body(const cr_stock_kdk_path_t *in, cr_stock_kdk_path_t *out) {
    out->count = 0;
    for (size_t i = 0; i < in->count; ++i) {
        cr_stock_kdk_point_t p = in->points[i];
        if (out->count) {
            cr_stock_kdk_point_t q = out->points[out->count - 1];
            float precision =
                4 * FLT_EPSILON *
                fmaxf(1, fmaxf(fmaxf(fabsf(p.x), fabsf(p.y)), fmaxf(fabsf(q.x), fabsf(q.y))));
            if (fabsf(p.x - q.x) <= precision && fabsf(p.y - q.y) <= precision) {
                continue;
            }
        }
        out->points[out->count++] = p;
    }
}
int cr_stock_exit_road_scene(const cr_stock_kdk_t *doc, const char *identifier, unsigned width,
                             unsigned height, cr_stock_exit_road_scene_t *out) {
    static cp_exit_model_t model;
    static cr_stock_exit_road_t road;
    cr_stock_exit_collection_t collections[CR_EXIT_ROAD_GROUP_CAPACITY];
    cr_stock_specular_properties_t specular;
    float shaft, head_width, arrow_height, bevel, center;
    unsigned count;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    memset(&road, 0, sizeof(road));
    if (!doc || !identifier || cp_exit_model_parse(&model, identifier) != CP_EXIT_MODEL_OK ||
        !cr_stock_exit_road_axes(doc, &model, collections, &count)) {
        goto fail;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (!cr_stock_exit_road_collection(doc, &model.prepared[collections[i].leg],
                                           &collections[i], &road)) {
            goto fail;
        }
    }
    const cr_stock_kdk_entry_t *fill = cr_stock_kdk_find(doc, "RecommendedArrowFillColor");
    if (!cr_stock_exit_road_emit(doc, &road, &out->meshes) ||
        !cr_stock_exit_road_markings(doc, &model, collections, count, &out->markings) ||
        !cr_stock_exit_road_arrows(doc, &model, collections, count, out->routes,
                                   &out->arrow_count) ||
        !cr_stock_exit_road_camera_center(doc, &model, &center) ||
        !cr_stock_exitview_camera(doc, center, width, height, &out->camera) ||
        !scalar(doc, "ArrowLineWidth", &shaft) || !scalar(doc, "ArrowHeadWidth", &head_width) ||
        !scalar(doc, "ArrowHeight", &arrow_height) || !scalar(doc, "ArrowBevelRadius", &bevel) ||
        !scalar(doc, "FogStart", &out->road.fog_start) ||
        !scalar(doc, "FogEnd", &out->road.fog_end) ||
        !cr_stock_specular_properties_from_kdk(doc, &specular) || !fill ||
        fill->type != CR_STOCK_COLOR || fill->count != 1) {
        goto fail;
    }
    memcpy(out->road.light_direction, specular.light_direction, sizeof(out->road.light_direction));
    uint32_t color = fill->colors[0];
    unsigned char bgr[3] = {(unsigned char)color, (unsigned char)(color >> 8),
                            (unsigned char)(color >> 16)};
    for (unsigned i = 0; i < out->arrow_count; ++i) {
        cr_stock_kdk_path_t body;
        arrow_body(&out->routes[i].body, &body);
        const cr_stock_exit_arrow_route_t *route = &out->routes[i];
        int built =
            route->head
                ? cr_stock_arrow_from_parameters(&body, &route->tip, shaft, head_width,
                                                 arrow_height, bevel, color, &out->arrows[i])
                : cr_stock_arrow_shaft_from_parameters(&body, &route->tip, shaft, arrow_height,
                                                       bevel, color, &out->arrows[i]);
        if (!built ||
            !cr_stock_specular_prepare(&specular, out->camera.view, out->camera.normal,
                                       out->camera.view_projection, bgr, &out->uniforms[i])) {
            goto fail;
        }
    }
    return 1;
fail:
    memset(out, 0, sizeof(*out));
    return 0;
}
void cr_stock_exit_road_scene_layers(const cr_stock_exit_road_scene_t *scene,
                                     cr_stock_exit_scene_layer_t out[CR_EXIT_SCENE_LAYERS]) {
    const cr_stock_exit_road_mesh_t *slots = scene->meshes.slots;
    const cr_stock_exit_scene_layer_t layers[CR_EXIT_SCENE_LAYERS] = {
        {&slots[CR_EXIT_SLOT_ROAD], CR_EXIT_TEXTURE_RAMP},
        {&slots[CR_EXIT_SLOT_HOV], CR_EXIT_TEXTURE_HOV_LANE},
        {&slots[CR_EXIT_SLOT_TRANSITION], CR_EXIT_TEXTURE_RAMP},
        {&slots[CR_EXIT_SLOT_BORDER], CR_EXIT_TEXTURE_BORDER},
        {&slots[CR_EXIT_SLOT_BETWEEN], CR_EXIT_TEXTURE_DASH},
        {&slots[CR_EXIT_SLOT_KIND_10], CR_EXIT_TEXTURE_SOLID},
        {&scene->markings.ramp, CR_EXIT_TEXTURE_DASHRAMP},
        {&scene->markings.triangle, CR_EXIT_TEXTURE_TRIANGLE}};
    memcpy(out, layers, sizeof(layers));
}
