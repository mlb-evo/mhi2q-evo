/* Host data adapter: JSON and binary output files are data, not diagnostics. */
#include "../../src/maneuver_render/stock_material.h"
#include <stdio.h>

static void values(const char *name, const float *p, size_t count) {
    size_t i;
    printf("\"%s\":[", name);
    for (i = 0; i < count; ++i) {
        printf("%s%.9g", i ? "," : "", (double)p[i]);
    }
    putchar(']');
}
int main(int argc, char **argv) {
    cr_stock_material_t material;
    cr_stock_specular_properties_t p = {{0, 3, 4}, {2, 0, 0}, 0.25f, 0.5f, 24};
    cr_stock_specular_uniforms_t u;
    cr_stock_road_properties_t road_p = {{0, 3, 4}, 700, 1400};
    cr_stock_road_uniforms_t road_u;
    const unsigned char bgr[] = {222, 138, 82};
    float model[16], normal[16], mvp[16];
    FILE *file;
    size_t i, written;
    int closed;
    if (argc != 4 || !cr_stock_material_load(argv[1], &material)) {
        return 1;
    }
    file = fopen(argv[2], "wb");
    if (!file) {
        cr_stock_material_free(&material);
        return 2;
    }
    written = fwrite(material.program.data, 1, material.program.size, file);
    closed = fclose(file);
    if (written != material.program.size || closed) {
        cr_stock_material_free(&material);
        return 3;
    }
    for (i = 0; i < 16; ++i) {
        model[i] = (float)(i + 1);
    }
    for (i = 0; i < 16; ++i) {
        normal[i] = (float)(i + 21);
        mvp[i] = (float)(i + 41);
    }
    if (!cr_stock_specular_prepare(&p, model, normal, mvp, bgr, &u)) {
        cr_stock_material_free(&material);
        return 4;
    }
    printf("{\"version\":\"%s\",\"binary_format\":%u,\"program_bytes\":%lu,\"uniforms\":[",
           material.version, (unsigned)material.binary_format,
           (unsigned long)material.program.size);
    for (i = 0; i < material.uniform_count; ++i) {
        printf("%s\"%s\"", i ? "," : "", material.uniforms[i]);
    }
    printf("],\"synthetic_uniforms\":{");
    values("u_color", u.color, 4);
    putchar(',');
    values("u_lightVec", u.light, 3);
    putchar(',');
    values("u_ambient", u.ambient, 2);
    putchar(',');
    values("u_modelViewMatrix", u.model_view, 16);
    putchar(',');
    values("u_normalMatrix", u.normal, 16);
    putchar(',');
    values("u_shininess", &u.shininess, 1);
    putchar(',');
    values("u_specularColor", u.specular_color, 3);
    putchar(',');
    values("u_specularLightDirection", u.specular_direction, 3);
    printf("},\"road\":");
    cr_stock_material_free(&material);
    if (!cr_stock_road_material_load(argv[1], &material)) {
        return 5;
    }
    file = fopen(argv[3], "wb");
    if (!file) {
        cr_stock_material_free(&material);
        return 6;
    }
    written = fwrite(material.program.data, 1, material.program.size, file);
    closed = fclose(file);
    if (written != material.program.size || closed) {
        cr_stock_material_free(&material);
        return 7;
    }
    printf("{\"version\":\"%s\",\"binary_format\":%u,\"program_bytes\":%lu,\"uniforms\":[",
           material.version, (unsigned)material.binary_format,
           (unsigned long)material.program.size);
    for (i = 0; i < material.uniform_count; ++i) {
        printf("%s\"%s\"", i ? "," : "", material.uniforms[i]);
    }
    if (!cr_stock_road_prepare(&road_p, mvp, bgr, &road_u)) {
        cr_stock_material_free(&material);
        return 8;
    }
    printf("]},\"road_synthetic_uniforms\":{");
    values("u_lightVec", road_u.light, 3);
    putchar(',');
    values("u_ambient", road_u.ambient, 2);
    putchar(',');
    values("u_fogStart", &road_u.fog_start, 1);
    putchar(',');
    values("u_fogEnd", &road_u.fog_end, 1);
    putchar(',');
    values("u_mvpMatrix", road_u.mvp, 16);
    puts("}}");
    cr_stock_material_free(&material);
    return 0;
}
