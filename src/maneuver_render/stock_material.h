#ifndef CR_STOCK_MATERIAL_H
#define CR_STOCK_MATERIAL_H
#include "stock_resources.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Observed material section protocol; section size includes the header. */
enum {
    CR_STOCK_MATERIAL_VERSION = 0,
    CR_STOCK_MATERIAL_UNIFORMS = 4,
    CR_STOCK_MATERIAL_FORMAT = 6,
    CR_STOCK_MATERIAL_PROGRAM = 8,
    CR_STOCK_MATERIAL_HEADER_BYTES = 8,
    CR_STOCK_MATERIAL_CODEC_INITIAL = 0x89,
    CR_STOCK_MATERIAL_BYTE_MASK = 0xff,
    CR_STOCK_COLOR_CHANNEL_MAX = 255,
    /* Reader budgets, not wire limits. */
    CR_STOCK_MATERIAL_MAX_UNIFORMS = 16,
    CR_STOCK_MATERIAL_NAME_BYTES = 64,
    CR_STOCK_MATERIAL_VERSION_BYTES = 16
};
typedef struct {
    char version[CR_STOCK_MATERIAL_VERSION_BYTES];
    uint32_t binary_format;
    size_t uniform_count;
    char uniforms[CR_STOCK_MATERIAL_MAX_UNIFORMS][CR_STOCK_MATERIAL_NAME_BYTES];
    cr_stock_blob_t program;
} cr_stock_material_t;
/* Binary-only profile: version, format, encoded names and encoded program.
 * Rejects missing/duplicate/unknown sections. Owns decoded program bytes.
 * Free before reuse; failure clears output. No GL or diagnostic output. */
int cr_stock_material_parse(const void *data, size_t bytes, cr_stock_material_t *out);
int cr_stock_material_load(const char *root, cr_stock_material_t *out);
/* Original no-vertex-color fadeout road material; same section codec.
 * This only loads bytes, without selecting a scene profile or creating GL state. */
int cr_stock_road_material_load(const char *root, cr_stock_material_t *out);
void cr_stock_material_free(cr_stock_material_t *material);

typedef struct {
    /* Native properties directions. Fixed initialization copies XML unchanged;
     * animated/interpolated scene transforms remain outside this interface. */
    float light_direction[3], specular_direction[3];
    float ambient, specular, shininess;
} cr_stock_specular_properties_t;
/* Original fixed-scene initialization: LightDirection is required from KDK.
 * Absent optional SpecularLightDirection/ArrowAmbientFactor/ArrowSpecularPower/
 * ArrowShininess use recovered P5092 defaults. Explicit malformed values fail.
 * Copies directions unchanged, matching native config-to-properties initialization.
 * Not the animated/interpolated scene path. Failure clears output. */
int cr_stock_specular_properties_from_kdk(const cr_stock_kdk_t *doc,
                                          cr_stock_specular_properties_t *out);
typedef struct {
    /* Three column-major matrices: view, full normal, and framework P*(V*M).
     * Matrices are passed through; identity-model camera supplies view_projection. */
    float model_view[16], normal[16], mvp[16], light[3], specular_direction[3];
    float ambient[2], specular_color[3], shininess, color[4];
} cr_stock_specular_uniforms_t;
/* Native material arithmetic plus explicit framework MVP, without defaults.
 * Zero/nonfinite directions fail. Scalars are finite, without invented clamps.
 * No world-light transform or scene/model matrix is inferred. */
int cr_stock_specular_prepare(const cr_stock_specular_properties_t *properties,
                              const float model_view[16], const float normal[16],
                              const float mvp[16], const unsigned char bgr[3],
                              cr_stock_specular_uniforms_t *out);
typedef struct {
    float light_direction[3], fog_start, fog_end;
} cr_stock_road_properties_t;
typedef struct {
    float mvp[16], light[3], ambient[2], fog_start, fog_end, color[4];
} cr_stock_road_uniforms_t;
/* Fixed fadeout properties from original XML; requires FadeEdges=1.
 * This is our fixed-scene input, not native animated fade-controller emulation. */
int cr_stock_road_properties_from_kdk(const cr_stock_kdk_t *doc, cr_stock_road_properties_t *out);
/* Native common-road arithmetic. Finite, unequal fog endpoints required.
 * Matrices pass through, BGR becomes RGBA with alpha=1. Failure clears output. */
int cr_stock_road_prepare(const cr_stock_road_properties_t *properties, const float mvp[16],
                          const unsigned char bgr[3], cr_stock_road_uniforms_t *out);
#ifdef __cplusplus
}
#endif
#endif
