#include "stock_original.h"
#include "visual_style.h"
#include "../../build/stock-rgi-resources/stock_embedded_resources.h"
static cr_stock_kdk_t *original, *exitview;
const cr_stock_kdk_t *cr_stock_original_exitview(void) {
    if (!exitview &&
        !cr_stock_kdk_parse(cr_embedded_exitview, sizeof(cr_embedded_exitview), &exitview)) {
        return NULL;
    }
    return exitview;
}
const cr_stock_kdk_t *cr_stock_original_kdk(void) {
    if (!original && !cr_stock_kdk_parse(cr_embedded_kdk, sizeof(cr_embedded_kdk), &original)) {
        return NULL;
    }
    return original;
}
int cr_stock_original_specular(cr_stock_material_t *out) {
    return cr_stock_material_parse(cr_embedded_specular, sizeof(cr_embedded_specular), out);
}
int cr_stock_original_texture(cr_stock_material_t *out) {
    return cr_stock_material_parse(cr_embedded_texture, sizeof(cr_embedded_texture), out);
}
void cr_stock_original_shutdown(void) {
    cr_stock_kdk_free(original);
    original = NULL;
    cr_stock_kdk_free(exitview);
    exitview = NULL;
}
float cr_stock_original_units(void) {
    /* Coordinate bridge only: preserve the route interface's 0.182-unit head
     * reach while taking every mesh proportion from the original profile. */
    const float route_head_reach = 0.182f;
    const cr_stock_kdk_entry_t *length =
        cr_stock_kdk_find(cr_stock_original_kdk(), "ArrowHeadLength");
    return length && length->type == CR_STOCK_SIZE && length->count == 1
               ? length->numbers[0] / route_head_reach
               : 0;
}

const cr_stock_arrival_resource_t *cr_stock_original_arrival(int direction) {
    return &cr_embedded_arrivals[direction < 0 ? 1 : direction > 0 ? 2 : 0];
}

const cr_stock_visibility_resource_t *cr_stock_original_visibility(void) {
    return &cr_embedded_visibility;
}

const cr_stock_exitview_resource_t *cr_stock_original_exitview_resources(void) {
    return &cr_embedded_exit_resources;
}
