/* Host data adapter: stdout is JSON fixture data, not diagnostic output. */
#include "../../src/maneuver_render/stock_kdk_camera.h"
#include "../../src/maneuver_render/stock_material.h"
#include <stdio.h>
static void matrix(const char *name, const float *values) {
    unsigned i;
    printf("\"%s\":[", name);
    for (i = 0; i < 16; ++i) {
        printf("%s%.9g", i ? "," : "", (double)values[i]);
    }
    putchar(']');
}
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_kdk_camera_t camera;
    cr_stock_material_t material;
    cr_stock_specular_properties_t properties;
    cr_stock_specular_uniforms_t uniforms;
    const cr_stock_kdk_entry_t *color;
    unsigned width, height;
    float up[3];
    unsigned char bgr[3];
    if (argc != 2 || scanf("%u %u %f %f %f", &width, &height, &up[0], &up[1], &up[2]) != 5 ||
        !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    color = cr_stock_kdk_find(doc, "RecommendedArrowColor");
    if (!color || color->type != CR_STOCK_COLOR || color->count != 1 ||
        !cr_stock_kdk_camera_build(doc, up, width, height, &camera) ||
        !cr_stock_specular_properties_from_kdk(doc, &properties) ||
        !cr_stock_material_load(argv[1], &material)) {
        cr_stock_kdk_free(doc);
        return 2;
    }
    bgr[0] = (unsigned char)color->colors[0];
    bgr[1] = (unsigned char)(color->colors[0] >> 8);
    bgr[2] = (unsigned char)(color->colors[0] >> 16);
    if (!cr_stock_specular_prepare(&properties, camera.view, camera.normal, camera.view_projection,
                                   bgr, &uniforms)) {
        cr_stock_material_free(&material);
        cr_stock_kdk_free(doc);
        return 3;
    }
    printf("{\"material_uniform_count\":%lu,\"program_bytes\":%lu,",
           (unsigned long)material.uniform_count, (unsigned long)material.program.size);
    matrix("view", uniforms.model_view);
    putchar(',');
    matrix("normal", uniforms.normal);
    putchar(',');
    matrix("projection", camera.projection);
    putchar(',');
    matrix("u_mvpMatrix", uniforms.mvp);
    puts("}");
    cr_stock_material_free(&material);
    cr_stock_kdk_free(doc);
    return 0;
}
