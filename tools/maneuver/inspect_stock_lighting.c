/* Host fixture adapter: stdout is numeric JSON data, not diagnostic logging. */
#include "../../src/maneuver_render/stock_material.h"
#include <stdio.h>
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_specular_properties_t p;
    if (argc != 2 || !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    if (!cr_stock_specular_properties_from_kdk(doc, &p)) {
        cr_stock_kdk_free(doc);
        return 2;
    }
    printf("[%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g]\n", (double)p.light_direction[0],
           (double)p.light_direction[1], (double)p.light_direction[2],
           (double)p.specular_direction[0], (double)p.specular_direction[1],
           (double)p.specular_direction[2], (double)p.ambient, (double)p.specular,
           (double)p.shininess);
    cr_stock_kdk_free(doc);
    return 0;
}
