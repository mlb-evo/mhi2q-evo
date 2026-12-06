#ifndef CR_STOCK_ORIGINAL_H
#define CR_STOCK_ORIGINAL_H
#include "stock_material.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Render-thread-only immutable original XML, valid until shutdown. */
const cr_stock_kdk_t *cr_stock_original_kdk(void);
const cr_stock_kdk_t *cr_stock_original_exitview(void);
/* ExitView textures by profile name, in the order embedded. The road uses
 * the ramp texture: RoadTexture is empty, so native draws RoadColor, which the
 * ramp texture repeats throughout. */
enum {
    CR_EXIT_TEXTURE_RAMP,     /* RampTexture */
    CR_EXIT_TEXTURE_DASH,     /* BetweenMarkingTexture */
    CR_EXIT_TEXTURE_BORDER,   /* BorderMarkingTexture */
    CR_EXIT_TEXTURE_SOLID,    /* BetweenMarkingTextureSolid */
    CR_EXIT_TEXTURE_DASHRAMP, /* RampMarkingTexture */
    CR_EXIT_TEXTURE_TRIANGLE, /* TriangleMarkingTexture */
    CR_EXIT_TEXTURE_HOV_LANE, /* HOVLaneTexture */
    CR_EXIT_TEXTURES
};
typedef struct {
    const unsigned char *layout_xml;
    size_t layout_bytes;
    int x, y, width, height;
    struct {
        const unsigned char *bytes;
        size_t size;
    } textures[CR_EXIT_TEXTURES];
} cr_stock_exitview_resource_t;
const cr_stock_exitview_resource_t *cr_stock_original_exitview_resources(void);
int cr_stock_original_specular(cr_stock_material_t *out);
int cr_stock_original_texture(cr_stock_material_t *out);
/* Complete original BitmapStacker artwork; sign of maneuver direction selects
 * the XML center/left/right mapping. Layout is in native GuidanceView pixels. */
typedef struct {
    const unsigned char *xml;
    size_t xml_bytes;
    const unsigned char *png;
    size_t bytes;
    int x, y, width, height, clip_x, clip_y, clip_width, clip_height;
} cr_stock_arrival_resource_t;
const cr_stock_arrival_resource_t *cr_stock_original_arrival(int direction);
/* Complete immutable GuidanceView XML plus durations read from it at build time. */
typedef struct {
    const unsigned char *xml;
    size_t bytes;
    uint32_t blend_in_ms, blend_out_ms;
} cr_stock_visibility_resource_t;
const cr_stock_visibility_resource_t *cr_stock_original_visibility(void);
void cr_stock_original_shutdown(void);
float cr_stock_original_units(void);
#ifdef __cplusplus
}
#endif
#endif
