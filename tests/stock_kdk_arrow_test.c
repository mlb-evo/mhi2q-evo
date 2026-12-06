#include "../src/maneuver_render/stock_kdk_arrow.h"
#include <assert.h>
#include <math.h>
#include <float.h>
#include <stdio.h>
#include <string.h>
static const char xml[] =
    "<ExitViewConfig>"
    "<size name='ArrowLineWidth' value='10'/><size name='ArrowHeadWidth' value='20'/>"
    "<size name='ArrowHeadLength' value='30'/><size name='ArrowHeight' value='3'/>"
    "<size name='ArrowBevelRadius' value='0.5'/><color name='RecommendedArrowColor' "
    "value='0x123456'/>"
    "<bool name='UseRouteColorFromMapConfig' value='0'/><bool name='ArrowUse3DArrow' value='1'/>"
    "</ExitViewConfig>";
static cr_stock_kdk_arrow_t arrow;
static cr_stock_kdk_road_t roads[2];
static void axes(void) {
    memset(roads, 0, sizeof(roads));
    roads[0].axis.count = roads[1].axis.count = 2;
    roads[0].road_class = roads[1].road_class = 4;
    roads[0].axis.points[1].y = -100;
    roads[1].axis.points[1].y = 100;
}
#define rejected(doc, entrance, exit)                                                              \
    do {                                                                                           \
        assert(!cr_stock_kdk_arrow_build(doc, 1, roads, 2, entrance, exit, &arrow));               \
        assert(arrow.vertex_count == 0 && arrow.index_count == 0 && arrow.body.count == 0);        \
    } while (0)
static void native_width_vectors(void) {
    static const char profile[] = "<ExitViewConfig><size name='ArrowLineWidth' value='12'/>"
                                  "<size name='MinArrowLineWidth' value='12'/>"
                                  "<size name='MaxArrowLineWidth' value='18'/>"
                                  "<float name='CameraScale' value='1'/></ExitViewConfig>";
    /* Independent OEM 0xaaa0fc ARM outputs: road minimum helper controlled,
     * XML bindings checked separately in 0xeb5fe0's native field table. */
    static const struct {
        float road, camera, width;
    } vectors[] = {{11, .5f, 24}, {11, 1, 12},   {11, 2, 6},    {12, .5f, 24}, {12, 1, 12},
                   {12, 2, 6},    {16, .5f, 24}, {16, 1, 16},   {16, 2, 8},    {18, .5f, 24},
                   {18, 1, 18},   {18, 2, 9},    {30, .5f, 24}, {30, 1, 18},   {30, 2, 9}};
    cr_stock_kdk_t *doc = NULL;
    assert(cr_stock_kdk_parse(profile, sizeof(profile) - 1, &doc));
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        assert(fabsf(cr_stock_kdk_arrow_scale(doc, vectors[i].road, vectors[i].camera) * 12 -
                     vectors[i].width) < 1e-5f);
    }
    const float invalid[] = {0, -1, NAN, INFINITY};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert(cr_stock_kdk_arrow_scale(doc, invalid[i], 1) == 0);
        assert(cr_stock_kdk_arrow_scale(doc, 12, invalid[i]) == 0);
    }
    assert(cr_stock_kdk_arrow_scale(NULL, 12, 1) == 0);
    cr_stock_kdk_free(doc);
    /* Nonpositive min/max skip the corresponding native branch. In
     * particular, min<=0 skips camera compensation rather than clamping it. */
    static const struct {
        float raw, minimum, maximum, configured, camera, road, expected;
    } cases[] = {
        {12, 0, 18, 1, 2, 16, 16},    {12, -1, 18, 1, .5f, 16, 16}, {12, 12, 0, 1, 1, 30, 12},
        {12, 12, -1, 1, .5f, 30, 24}, {12, 0, 0, 1, .5f, 30, 12},   {12, 30, 18, 1, 1, 30, 30},
        {12, 12, 18, 2, 2, 18, 18},   {12, 12, 18, 2, 4, 18, 9},    {12, 12, 18, 2, 1, 18, 24},
        {0, 12, 18, 1, 1, 18, 0},     {-1, 12, 18, 1, 1, 18, 0},    {12, 12, 18, 0, 1, 18, 0},
        {12, 12, 18, -1, 1, 18, 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char source[256];
        int n = snprintf(source, sizeof(source),
                         "<ExitViewConfig><size name='ArrowLineWidth' value='%.9g'/>"
                         "<size name='MinArrowLineWidth' value='%.9g'/>"
                         "<size name='MaxArrowLineWidth' value='%.9g'/>"
                         "<float name='CameraScale' value='%.9g'/></ExitViewConfig>",
                         (double)cases[i].raw, (double)cases[i].minimum, (double)cases[i].maximum,
                         (double)cases[i].configured);
        assert(n > 0 && (size_t)n < sizeof(source));
        assert(cr_stock_kdk_parse(source, (size_t)n, &doc));
        float scale = cr_stock_kdk_arrow_scale(doc, cases[i].road, cases[i].camera);
        if (cases[i].expected == 0) {
            assert(scale == 0);
        } else {
            assert(fabsf(scale * cases[i].raw - cases[i].expected) < 1e-5f);
        }
        cr_stock_kdk_free(doc);
    }
}
static void scaled_geometry(const cr_stock_kdk_t *doc) {
    static cr_stock_kdk_arrow_t original;
    axes();
    assert(cr_stock_kdk_arrow_build(doc, 1, roads, 2, 0, 1, &original));
    const float scales[] = {.5f, 1.5f, 2};
    for (size_t i = 0; i < sizeof(scales) / sizeof(scales[0]); ++i) {
        float scale = scales[i];
        axes();
        roads[0].axis.points[1].y *= scale;
        roads[1].axis.points[1].y *= scale;
        assert(cr_stock_kdk_arrow_build(doc, scale, roads, 2, 0, 1, &arrow));
        assert(arrow.vertex_count == original.vertex_count &&
               arrow.index_count == original.index_count);
        assert(!memcmp(arrow.indices, original.indices,
                       original.index_count * sizeof(arrow.indices[0])));
        assert(fabsf(arrow.body.points[1].y - 70 * scale) < 1e-5f);
        assert(fabsf(arrow.tip.y - 100 * scale) < 1e-5f);
        for (size_t j = 0; j < arrow.vertex_count; ++j) {
            assert(fabsf(arrow.vertices[j].x - original.vertices[j].x * scale) < 1e-4f);
            assert(fabsf(arrow.vertices[j].y - original.vertices[j].y * scale) < 1e-4f);
            assert(fabsf(arrow.vertices[j].z - original.vertices[j].z * scale) < 1e-4f);
            assert(fabsf(arrow.normals[j].x - original.normals[j].x) < 1e-5f);
            assert(fabsf(arrow.normals[j].y - original.normals[j].y) < 1e-5f);
            assert(fabsf(arrow.normals[j].z - original.normals[j].z) < 1e-5f);
        }
    }
    cr_stock_kdk_path_t body = {0};
    body.count = 2;
    body.points[0] = (cr_stock_kdk_point_t){0, -100, 0};
    body.points[1] = (cr_stock_kdk_point_t){0, 70, 0};
    assert(cr_stock_kdk_arrow_from_body(doc, 2, &body, &arrow));
    assert(arrow.tip.y == 130 && arrow.tip.z == 6);
    float maximum_x = 0, maximum_z = 0;
    for (size_t i = 0; i < arrow.vertex_count; ++i) {
        maximum_x = fmaxf(maximum_x, fabsf(arrow.vertices[i].x));
        maximum_z = fmaxf(maximum_z, arrow.vertices[i].z);
    }
    assert(fabsf(maximum_x - 20) < 1e-5f && maximum_z == 7);
    assert(cr_stock_kdk_shaft_from_body(doc, 2, &body, &arrow));
    maximum_x = maximum_z = 0;
    for (size_t i = 0; i < arrow.vertex_count; ++i) {
        maximum_x = fmaxf(maximum_x, fabsf(arrow.vertices[i].x));
        maximum_z = fmaxf(maximum_z, arrow.vertices[i].z);
    }
    assert(maximum_x == 10 && maximum_z == 7);
    axes();
    roads[1].axis.points[1].y = 50;
    assert(cr_stock_kdk_arrow_build(doc, 1, roads, 2, 0, 1, &arrow));
    assert(!cr_stock_kdk_arrow_build(doc, 1.5f, roads, 2, 0, 1, &arrow));
    assert(!strcmp(arrow.failure, "arrow-head-room") && arrow.vertex_count == 0);
    const float invalid[] = {0, -1, NAN, INFINITY, FLT_MAX};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert(!cr_stock_kdk_arrow_build(doc, invalid[i], roads, 2, 0, 1, &arrow) &&
               !arrow.vertex_count);
        assert(!cr_stock_kdk_arrow_from_body(doc, invalid[i], &body, &arrow) &&
               !arrow.vertex_count);
        assert(!cr_stock_kdk_shaft_from_body(doc, invalid[i], &body, &arrow) &&
               !arrow.vertex_count);
    }
    assert(cr_stock_kdk_arrow_scale(doc, 12, 1) == 0); /* Required scale fields missing. */
}
/* EAA070 (ArrowMesh with the 3D flag clear) on the saved library: shaft
 * 6.5, height 3, bevel 0.3, the tip unset as ExitView passes it. */
static void native_shaft_vectors(void) {
    static const unsigned short faces[] = {
        4,  2,  5,  4,  1,  2,  4,  0,  1,  3,  0,  4,  10, 8,  11, 10, 7,  8,  9,  7,  10, 9,  6,
        7,  16, 14, 17, 16, 13, 14, 15, 13, 16, 15, 12, 13, 7,  5,  8,  7,  4,  5,  7,  3,  4,  6,
        3,  7,  1,  17, 2,  1,  16, 17, 1,  15, 16, 0,  15, 1,  18, 24, 19, 24, 25, 19, 19, 25, 20,
        25, 26, 20, 26, 21, 20, 26, 22, 21, 27, 23, 26, 23, 22, 26, 24, 27, 26, 24, 26, 25};
    static const struct {
        unsigned index;
        float vertex[3], normal[3];
    } samples[] = {{0, {2.95f, 0, 3.3f}, {0, 0, 1}},
                   {2, {-17.3614388f, 91.3192825f, 3.3f}, {0, 0, 1}},
                   {7, {-3.25f, 49.2327766f, 3}, {-0.988273084f, -0.152696595f, 0}},
                   {12, {3.25f, 0, 0}, {0.21681571f, -0.975670695f, -0.032522358f}},
                   {13, {3.25f, 50.7672234f, 0}, {0.988273084f, 0.15269658f, 0}},
                   {24, {-2.95f, -0.3f, 0}, {0, -1, 0}}};
    static cr_stock_kdk_arrow_t shaft;
    cr_stock_kdk_path_t body = {0};
    const cr_stock_kdk_point_t unset = {0, 0, 0};
    body.count = 3;
    body.points[1] = (cr_stock_kdk_point_t){0, 50, 0};
    body.points[2] = (cr_stock_kdk_point_t){-20, 90, 0};
    assert(cr_stock_arrow_shaft_from_parameters(&body, &unset, 6.5f, 3, .3f, 0x123456, &shaft));
    assert(shaft.vertex_count == 28 && shaft.index_count == sizeof(faces) / sizeof(faces[0]) &&
           !memcmp(shaft.indices, faces, sizeof(faces)) && !shaft.top_count &&
           shaft.color == 0x123456);
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        const cr_stock_kdk_point_t v = shaft.vertices[samples[i].index],
                                   n = shaft.normals[samples[i].index];
        assert(fabsf(v.x - samples[i].vertex[0]) < 1e-4f &&
               fabsf(v.y - samples[i].vertex[1]) < 1e-4f &&
               fabsf(v.z - samples[i].vertex[2]) < 1e-4f);
        assert(fabsf(n.x - samples[i].normal[0]) < 1e-5f &&
               fabsf(n.y - samples[i].normal[1]) < 1e-5f &&
               fabsf(n.z - samples[i].normal[2]) < 1e-5f);
    }
    /* Near and collinear samples are dropped as native does: 22 vertices. */
    body.count = 5;
    body.points[1] = (cr_stock_kdk_point_t){0, .05f, 0};
    body.points[2] = (cr_stock_kdk_point_t){0, 40, 0};
    body.points[3] = (cr_stock_kdk_point_t){.02f, 40.03f, 0};
    body.points[4] = (cr_stock_kdk_point_t){0, 80, 0};
    assert(cr_stock_arrow_shaft_from_parameters(&body, &unset, 6.5f, 3, .3f, 0, &shaft) &&
           shaft.vertex_count == 22 && shaft.index_count == 60);
    assert(!cr_stock_arrow_shaft_from_parameters(&body, &unset, .6f, 3, .3f, 0, &shaft) &&
           !shaft.vertex_count);
}
int main(void) {
    cr_stock_kdk_t *doc = NULL;
    size_t i;
    float ymax = -INFINITY, zmin = INFINITY, zmax = -INFINITY;
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    axes();
    assert(cr_stock_kdk_arrow_build(doc, 1, roads, 2, 0, 1, &arrow));
    assert(arrow.vertex_count == 54 && arrow.index_count == 210 && arrow.color == 0x123456);
    assert(arrow.body.count == 2 && arrow.body.points[1].y == 70 && arrow.tip.y == 100 &&
           arrow.tip.z == 3);
    for (i = 0; i < arrow.top_count; ++i) {
        if (arrow.top[i].y > ymax) {
            ymax = arrow.top[i].y;
        }
    }
    assert(fabsf(ymax - 98.418861f) < 1e-4f);
    for (i = 0; i < arrow.vertex_count; ++i) {
        float z = arrow.vertices[i].z;
        if (z < zmin) {
            zmin = z;
        }
        if (z > zmax) {
            zmax = z;
        }
    }
    assert(zmin == 0 && zmax == 3.5f);
    for (i = 0; i < arrow.index_count; ++i) {
        assert(arrow.indices[i] < arrow.vertex_count);
    }
    roads[1].axis.points[1] = (cr_stock_kdk_point_t){100, 0, 0};
    assert(cr_stock_kdk_arrow_build(doc, 1, roads, 2, 0, 1, &arrow) && arrow.vertex_count == 60 &&
           arrow.index_count == 240);
    assert(arrow.body.count == 3 && arrow.body.points[2].x == 70 && arrow.tip.x == 100);
    /* A short final PSF segment on the same line shares head room with its predecessor. */
    roads[1].axis.count = 3;
    roads[1].axis.points[1] = (cr_stock_kdk_point_t){95, 0, 0};
    roads[1].axis.points[2] = (cr_stock_kdk_point_t){100, 0, 0};
    assert(cr_stock_kdk_arrow_build(doc, 1, roads, 2, 0, 1, &arrow));
    assert(arrow.tip.x == 100 && arrow.body.points[2].x == 70);
    rejected(doc, 0, 0);
    rejected(doc, 2, 0);
    rejected(NULL, 0, 1);
    axes();
    roads[1].axis.points[1].y = 20;
    rejected(doc, 0, 1);
    axes();
    roads[0].axis.points[1].x = NAN;
    rejected(doc, 0, 1);
    axes();
    roads[0].axis.points[1].z = 1;
    rejected(doc, 0, 1);
    axes();
    roads[0].axis.points[1] = (cr_stock_kdk_point_t){0, 0, 0};
    rejected(doc, 0, 1);
    axes();
    roads[0].axis.points[0].x = 1;
    rejected(doc, 0, 1);
    axes();
    roads[0].road_class = 7;
    rejected(doc, 0, 1);
    axes();
    roads[0].axis.count = CR_STOCK_KDK_MAX_POINTS + 1;
    rejected(doc, 0, 1);
    scaled_geometry(doc);
    cr_stock_kdk_free(doc);
    native_width_vectors();
    native_shaft_vectors();
    return 0;
}
