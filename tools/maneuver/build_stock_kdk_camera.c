/* Host data adapter: stdout is JSON, stdin is numeric fixture data, not logs. */
#include "../../src/maneuver_render/stock_kdk_camera.h"
#include <stdio.h>

static void array(const char *name, const float *v, unsigned n) {
    unsigned i;
    printf("\"%s\":[", name);
    for (i = 0; i < n; ++i) {
        printf("%s%.9g", i ? "," : "", (double)v[i]);
    }
    putchar(']');
}
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_kdk_camera_t camera;
    float up[3];
    unsigned width, height;
    if (argc != 2 || scanf("%u %u %f %f %f", &width, &height, &up[0], &up[1], &up[2]) != 5 ||
        !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    if (!cr_stock_kdk_camera_build(doc, up, width, height, &camera)) {
        cr_stock_kdk_free(doc);
        return 2;
    }
    putchar('{');
    array("view", camera.view, 16);
    putchar(',');
    array("projection", camera.projection, 16);
    putchar(',');
    array("view_projection", camera.view_projection, 16);
    putchar(',');
    array("normal", camera.normal, 16);
    puts("}");
    cr_stock_kdk_free(doc);
    return 0;
}
