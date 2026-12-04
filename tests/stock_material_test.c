#include "../src/maneuver_render/stock_material.h"
#include <assert.h>
#include <math.h>
#include <string.h>
/* Independent literal wire vector shared with the Python/native codec checks.
 * Decoded program: 00 01 02 ff 00. Names: u_a, NUL, NUL. */
static const unsigned char fixture[] = {
    0,    0, 0, 0, 16,   0,    0, 0, '8', '.',  '1',  '.',  '4',  0,   0, 0, 6,    0,    0,    0,
    12,   0, 0, 0, 0x40, 0x87, 0, 0, 4,   0,    0,    0,    13,   0,   0, 0, 0xfc, 0xa0, 0x3e, 0xc1,
    0xc2, 8, 0, 0, 0,    13,   0, 0, 0,   0x89, 0x8b, 0x8e, 0x70, 0x8f};
static void rejected(const void *data, size_t size) {
    cr_stock_material_t m, empty;
    memset(&m, 0xa5, sizeof(m));
    memset(&empty, 0, sizeof(empty));
    assert(!cr_stock_material_parse(data, size, &m));
    assert(!memcmp(&m, &empty, sizeof(m)));
}
static void prepare_test(void) {
    cr_stock_specular_properties_t p = {{0, 3, 4}, {2, 0, 0}, 0.25f, 0.5f, 24};
    cr_stock_specular_uniforms_t u, empty;
    float mat4[16], normal4[16], mvp[16];
    const unsigned char bgr[] = {222, 138, 82};
    size_t i;
    for (i = 0; i < 16; ++i) {
        mat4[i] = (float)(i + 1);
    }
    for (i = 0; i < 16; ++i) {
        normal4[i] = (float)(i + 21);
        mvp[i] = (float)(i + 41);
    }
    assert(cr_stock_specular_prepare(&p, mat4, normal4, mvp, bgr, &u));
    assert(!memcmp(mat4, u.model_view, sizeof(mat4)) &&
           !memcmp(normal4, u.normal, sizeof(normal4)));
    assert(fabsf(u.light[1] + 0.6f) < 1e-6f && fabsf(u.light[2] + 0.8f) < 1e-6f);
    assert(u.specular_direction[0] == 1 && u.specular_direction[1] == 0);
    assert(u.ambient[0] == 0.25f && u.ambient[1] == 0.75f);
    assert(u.specular_color[0] == 0.5f && u.specular_color[1] == 0.5f &&
           u.specular_color[2] == 0.5f);
    assert(u.shininess == 24 && u.color[3] == 1 && fabsf(u.color[0] - 82 / 255.0f) < 1e-6f);
    assert(fabsf(u.color[1] - 138 / 255.0f) < 1e-6f && fabsf(u.color[2] - 222 / 255.0f) < 1e-6f);
    memset(&empty, 0, sizeof(empty));
    assert(!memcmp(mvp, u.mvp, sizeof(mvp)));
    mvp[15] = NAN;
    assert(!cr_stock_specular_prepare(&p, mat4, normal4, mvp, bgr, &u) &&
           !memcmp(&u, &empty, sizeof(u)));
    mvp[15] = 56;
    assert(!cr_stock_specular_prepare(&p, mat4, normal4, NULL, bgr, &u));
    mat4[15] = NAN;
    assert(!cr_stock_specular_prepare(&p, mat4, normal4, mvp, bgr, &u) &&
           !memcmp(&u, &empty, sizeof(u)));
    mat4[15] = 16;
    p.light_direction[1] = p.light_direction[2] = 0;
    assert(!cr_stock_specular_prepare(&p, mat4, normal4, mvp, bgr, &u) &&
           !memcmp(&u, &empty, sizeof(u)));
    p.light_direction[1] = 3;
    p.shininess = INFINITY;
    assert(!cr_stock_specular_prepare(&p, mat4, normal4, mvp, bgr, &u));
    assert(!cr_stock_specular_prepare(NULL, mat4, normal4, mvp, bgr, &u));
    assert(!cr_stock_specular_prepare(&p, mat4, normal4, mvp, bgr, NULL));
}
static void properties_test(void) {
    static const char base[] =
        "<ExitViewConfig><position name='LightDirection' x='0' y='1' z='-5'/></ExitViewConfig>";
    static const char changed[] = "<ExitViewConfig>"
                                  "<position name='LightDirection' x='3' y='4' z='0'/>"
                                  "<position name='SpecularLightDirection' x='2' y='0' z='1'/>"
                                  "<float name='ArrowAmbientFactor' value='0.25'/>"
                                  "<size name='ArrowSpecularPower' value='0.5'/>"
                                  "<float name='ArrowShininess' value='24'/></ExitViewConfig>";
    static const char wrong[] =
        "<ExitViewConfig><bool name='LightDirection' value='1'/></ExitViewConfig>";
    cr_stock_kdk_t *doc = NULL;
    cr_stock_specular_properties_t p, empty;
    memset(&empty, 0, sizeof(empty));
    assert(cr_stock_kdk_parse(base, sizeof(base) - 1, &doc));
    assert(cr_stock_specular_properties_from_kdk(doc, &p));
    assert(p.light_direction[0] == 0 && p.light_direction[1] == 1 && p.light_direction[2] == -5);
    assert(p.specular_direction[0] == -1 && p.specular_direction[1] == 0.9f &&
           p.specular_direction[2] == -1);
    assert(p.ambient == 0.4f && p.specular == 1 && p.shininess == 8);
    doc->entries[0].numbers[1] = doc->entries[0].numbers[2] = 0;
    assert(!cr_stock_specular_properties_from_kdk(doc, &p) && !memcmp(&p, &empty, sizeof(p)));
    cr_stock_kdk_free(doc);
    assert(cr_stock_kdk_parse(changed, sizeof(changed) - 1, &doc));
    assert(cr_stock_specular_properties_from_kdk(doc, &p));
    assert(p.light_direction[0] == 3 && p.specular_direction[0] == 2 &&
           p.specular_direction[2] == 1);
    assert(p.ambient == 0.25f && p.specular == 0.5f && p.shininess == 24);
    doc->entries[2].type = CR_STOCK_BOOL;
    assert(!cr_stock_specular_properties_from_kdk(doc, &p) && !memcmp(&p, &empty, sizeof(p)));
    cr_stock_kdk_free(doc);
    assert(cr_stock_kdk_parse(wrong, sizeof(wrong) - 1, &doc));
    assert(!cr_stock_specular_properties_from_kdk(doc, &p));
    cr_stock_kdk_free(doc);
    assert(!cr_stock_specular_properties_from_kdk(NULL, &p) && !memcmp(&p, &empty, sizeof(p)));
    assert(!cr_stock_specular_properties_from_kdk(NULL, NULL));
}
static void road_test(void) {
    static const char xml[] = "<ExitViewConfig>"
                              "<position name='LightDirection' x='2' y='-3' z='6'/>"
                              "<size name='FogStart' value='12'/><size name='FogEnd' value='44'/>"
                              "<bool name='FadeEdges' value='1'/></ExitViewConfig>";
    cr_stock_kdk_t *doc;
    cr_stock_road_properties_t p, empty_p;
    cr_stock_road_uniforms_t u, empty;
    float mvp[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const unsigned char bgr[] = {222, 138, 82};
    memset(&empty, 0, sizeof(empty));
    memset(&empty_p, 0, sizeof(empty_p));
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    assert(cr_stock_road_properties_from_kdk(doc, &p));
    assert(cr_stock_road_prepare(&p, mvp, bgr, &u));
    assert(u.fog_start == -0.03125f && u.fog_end == 1.375f);
    assert(fabsf(u.light[0] + 2.0f / 7) < 1e-6f && fabsf(u.light[1] - 3.0f / 7) < 1e-6f &&
           fabsf(u.light[2] + 6.0f / 7) < 1e-6f);
    assert(u.ambient[0] == 0.2f && u.ambient[1] == 0.8f && u.color[3] == 1);
    assert(fabsf(u.color[0] - 82 / 255.0f) < 1e-6f && fabsf(u.color[2] - 222 / 255.0f) < 1e-6f);
    assert(!memcmp(u.mvp, mvp, sizeof(mvp)));
    p.fog_end = p.fog_start;
    assert(!cr_stock_road_prepare(&p, mvp, bgr, &u) && !memcmp(&u, &empty, sizeof(u)));
    p.fog_end = 44;
    mvp[15] = NAN;
    assert(!cr_stock_road_prepare(&p, mvp, bgr, &u) && !memcmp(&u, &empty, sizeof(u)));
    mvp[15] = 1;
    p.light_direction[0] = p.light_direction[1] = p.light_direction[2] = 0;
    assert(!cr_stock_road_prepare(&p, mvp, bgr, &u));
    assert(!cr_stock_road_prepare(NULL, mvp, bgr, &u));
    doc->entries[3].numbers[0] = 0;
    assert(!cr_stock_road_properties_from_kdk(doc, &p) && !memcmp(&p, &empty_p, sizeof(p)));
    doc->entries[3].numbers[0] = 1;
    doc->entries[1].type = CR_STOCK_BOOL;
    assert(!cr_stock_road_properties_from_kdk(doc, &p));
    doc->entries[1].type = CR_STOCK_SIZE;
    doc->entries[2].numbers[0] = 12;
    assert(!cr_stock_road_properties_from_kdk(doc, &p));
    assert(!cr_stock_road_properties_from_kdk(NULL, &p));
    cr_stock_kdk_free(doc);
}
int main(void) {
    cr_stock_material_t m;
    unsigned char bad[sizeof(fixture) + 16];
    size_t i;
    assert(cr_stock_material_parse(fixture, sizeof(fixture), &m));
    assert(!strcmp(m.version, "8.1.4") && m.binary_format == 0x8740);
    assert(m.uniform_count == 1 && !strcmp(m.uniforms[0], "u_a"));
    assert(m.program.size == 5 && !memcmp(m.program.data, "\0\1\2\xff\0", 5));
    cr_stock_material_free(&m);
    cr_stock_material_free(&m);
    for (i = 0; i < sizeof(fixture); ++i) {
        rejected(fixture, i);
    }
    rejected(NULL, sizeof(fixture));
    assert(!cr_stock_material_parse(fixture, sizeof(fixture), NULL));
    memcpy(bad, fixture, sizeof(fixture));
    bad[4] = 7;
    rejected(bad, sizeof(fixture));
    bad[4] = 255;
    rejected(bad, sizeof(fixture));
    memcpy(bad, fixture, sizeof(fixture));
    bad[28] = 9;
    rejected(bad, sizeof(fixture));
    bad[28] = 0;
    rejected(bad, sizeof(fixture));
    memcpy(bad, fixture, sizeof(fixture));
    bad[25] = 1; /* Format content is opaque to CPU parser. */
    assert(cr_stock_material_parse(bad, sizeof(fixture), &m));
    cr_stock_material_free(&m);
    memcpy(bad, fixture, sizeof(fixture));
    bad[40] = 0;
    rejected(bad, sizeof(fixture)); /* Nonzero byte after uniform padding. */
    memcpy(bad, fixture, sizeof(fixture));
    bad[39] = 0;
    rejected(bad, sizeof(fixture)); /* No terminator before decoded garbage. */
    memcpy(bad, fixture, sizeof(fixture));
    memcpy(bad + sizeof(fixture), fixture, 16);
    rejected(bad, sizeof(bad)); /* Duplicate section after allocated program. */
    /* Native ColorFadeoutLighting ends its table at the last name byte.
     * Keep following section adjacent: its header must not enter the name. */
    memcpy(bad, fixture, 36);
    bad[32] = 11; /* Uniform section: header + three encoded name bytes. */
    memcpy(bad + 36, fixture + 36, 3);
    memcpy(bad + 39, fixture + 41, sizeof(fixture) - 41);
    assert(cr_stock_material_parse(bad, sizeof(fixture) - 2, &m));
    assert(m.uniform_count == 1 && !strcmp(m.uniforms[0], "u_a"));
    assert(m.program.size == 5 && !memcmp(m.program.data, "\0\1\2\xff\0", 5));
    cr_stock_material_free(&m);
    road_test();
    prepare_test();
    properties_test();
    return 0;
}
