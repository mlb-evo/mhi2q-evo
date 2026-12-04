#include "../src/maneuver_render/stock_kdk_arrow.h"
#include <assert.h>
#include <math.h>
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
        assert(!cr_stock_kdk_arrow_build(doc, roads, 2, entrance, exit, &arrow));                  \
        assert(arrow.vertex_count == 0 && arrow.index_count == 0 && arrow.body.count == 0);        \
    } while (0)
int main(void) {
    cr_stock_kdk_t *doc = NULL;
    size_t i;
    float ymax = -INFINITY, zmin = INFINITY, zmax = -INFINITY;
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    axes();
    assert(cr_stock_kdk_arrow_build(doc, roads, 2, 0, 1, &arrow));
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
    assert(cr_stock_kdk_arrow_build(doc, roads, 2, 0, 1, &arrow) && arrow.vertex_count == 60 &&
           arrow.index_count == 240);
    assert(arrow.body.count == 3 && arrow.body.points[2].x == 70 && arrow.tip.x == 100);
    /* A short final PSF segment on the same line shares head room with its predecessor. */
    roads[1].axis.count = 3;
    roads[1].axis.points[1] = (cr_stock_kdk_point_t){95, 0, 0};
    roads[1].axis.points[2] = (cr_stock_kdk_point_t){100, 0, 0};
    assert(cr_stock_kdk_arrow_build(doc, roads, 2, 0, 1, &arrow));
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
    cr_stock_kdk_free(doc);
    return 0;
}
