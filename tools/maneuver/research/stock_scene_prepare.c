#include "stock_scene.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
int cr_stock_scene_prepare(const cr_stock_kdk_t *doc, const cr_stock_kdk_road_t *roads,
                           size_t count, size_t entrance, size_t exit, const float up[3],
                           unsigned width, unsigned height, cr_stock_scene_frame_t *out) {
    cr_stock_kdk_prepared_t *prepared;
    cr_stock_specular_properties_t arrow_properties;
    const cr_stock_kdk_entry_t *ground;
    unsigned char bgr[3];
    int ok = 0;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    ground = cr_stock_kdk_find(doc, "DrawGround");
    if (!ground || ground->type != CR_STOCK_BOOL || ground->count != 1 || ground->numbers[0] != 0 ||
        width > INT_MAX || height > INT_MAX) {
        return 0;
    }
    prepared = malloc(sizeof(*prepared));
    if (!prepared) {
        return 0;
    }
    if (!cr_stock_kdk_prepare(doc, roads, count, prepared) ||
        !cr_stock_kdk_build(doc, prepared, &out->road) ||
        !cr_stock_kdk_arrow_build(doc, 1, roads, count, entrance, exit, &out->arrow) ||
        !cr_stock_kdk_camera_build(doc, up, width, height, &out->camera) ||
        !cr_stock_road_properties_from_kdk(doc, &out->road_properties) ||
        !cr_stock_specular_properties_from_kdk(doc, &arrow_properties)) {
        goto done;
    }
    bgr[0] = (unsigned char)out->arrow.color;
    bgr[1] = (unsigned char)(out->arrow.color >> 8);
    bgr[2] = (unsigned char)(out->arrow.color >> 16);
    if (!cr_stock_specular_prepare(&arrow_properties, out->camera.view, out->camera.normal,
                                   out->camera.view_projection, bgr, &out->arrow_uniforms)) {
        goto done;
    }
    out->width = width;
    out->height = height;
    ok = 1;
done:
    free(prepared);
    if (!ok) {
        memset(out, 0, sizeof(*out));
    }
    return ok;
}
