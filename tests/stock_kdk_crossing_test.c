#include "../src/maneuver_render/stock_kdk_geometry.h"
#include <assert.h>
#include <math.h>
#include <string.h>

static const char xml[] = "<ExitViewConfig>"
                          "<sizeArray name='LaneWidth' value='20 18 16 12 10 5 4'/>"
                          "<sizeArray name='BorderMarkingWidth' value='4 3 3 3 2 1 1'/>"
                          "<bool name='ConsiderLaneNumberForStreetWidth' value='0'/>"
                          "<colorArray name='RoadColor' value='0x123456 0x123456 0x123456 0x123456 "
                          "0x123456 0x123456 0x123456'/>"
                          "<colorArray name='BorderMarkingColor' value='0xaabbcc 0xaabbcc 0xaabbcc "
                          "0xaabbcc 0xaabbcc 0xaabbcc 0xaabbcc'/>"
                          "</ExitViewConfig>";
static cr_stock_kdk_prepared_t prepared;
static cr_stock_kdk_mesh_t mesh;
static cr_stock_kdk_road_t roads[CR_STOCK_KDK_MAX_ROADS];
static void axes(void) {
    size_t i;
    memset(roads, 0, sizeof(roads));
    roads[0].axis.points[1].x = 100;
    roads[1].axis.points[1].y = 100;
    roads[2].axis.points[1].x = -100;
    roads[3].axis.points[1].y = -100;
    for (i = 0; i < CR_STOCK_KDK_MAX_ROADS; ++i) {
        roads[i].axis.count = 2;
        roads[i].road_class = 4;
        roads[i].lane_count = 3;
    }
}
static void rejected(const cr_stock_kdk_t *doc, size_t count) {
    assert(!cr_stock_kdk_prepare(doc, roads, count, &prepared));
    assert(prepared.road_count == 0 && prepared.central_contour.count == 0);
}
int main(void) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_kdk_road_t swap;
    size_t i;
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    axes();
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared));
    assert(prepared.road_count == 3 && prepared.central_class == 4 &&
           prepared.central_contour.count == 4);
    assert(prepared.central_contour.points[0].x == 5 && prepared.central_contour.points[0].y == 5);
    assert(prepared.central_contour.points[1].x == -5 && prepared.central_contour.points[1].y == 5);
    assert(prepared.central_contour.points[2].x == 0 && prepared.central_contour.points[2].y == -5);
    assert(prepared.central_contour.points[3].x == 0 && prepared.central_contour.points[3].y == -5);
    assert(fabsf(prepared.roads[0].cut_start[CR_STOCK_KDK_INNER_LEFT] - .05f) < 1e-6f);
    assert(fabsf(prepared.roads[0].cut_start[CR_STOCK_KDK_OUTER_LEFT] - .07f) < 1e-6f);
    assert(prepared.roads[0].cut_start[CR_STOCK_KDK_INNER_RIGHT] == 0);
    assert(cr_stock_kdk_build(doc, &prepared, &mesh) && mesh.count == 22);
    /* A valid cyclic rotation stays rotated, preserving the fan anchor. */
    swap = roads[2];
    roads[2] = roads[1];
    roads[1] = roads[0];
    roads[0] = swap;
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared));
    assert(prepared.central_contour.points[0].x == 0 && prepared.central_contour.points[0].y == -5);
    /* A reversed circular order is sorted. Output roads retain input identity. */
    axes();
    swap = roads[0];
    roads[0] = roads[2];
    roads[2] = swap;
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared));
    assert(prepared.central_contour.points[0].x == 5 && prepared.central_contour.points[0].y == 5);
    assert(prepared.roads[0].axis.points[1].x == -100 &&
           prepared.roads[0].cut_start[CR_STOCK_KDK_INNER_LEFT] == 0);
    axes();
    roads[1].road_class = 3;
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared) && prepared.central_class == 4);
    axes();
    roads[0].road_class = 3;
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared) && prepared.central_class == 4);
    axes();
    roads[1].road_class = 3;
    roads[2].road_class = 6;
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared) && prepared.central_class == 3);
    /* Initial tangent, full side length and trimming across several samples
     * must agree; using the endpoint direction or first-segment fraction fails. */
    axes();
    roads[0].axis.count = 6;
    roads[0].axis.points[1] = (cr_stock_kdk_point_t){2, 0, 0};
    roads[0].axis.points[2] = (cr_stock_kdk_point_t){4, 0, 0};
    roads[0].axis.points[3] = (cr_stock_kdk_point_t){30, 0, 0};
    roads[0].axis.points[4] = (cr_stock_kdk_point_t){60, 10, 0};
    roads[0].axis.points[5] = (cr_stock_kdk_point_t){100, 40, 0};
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared));
    assert(prepared.roads[0].axis.count == 6);
    assert(prepared.central_contour.points[0].x == 5 && prepared.central_contour.points[0].y == 5);
    {
        cr_stock_kdk_path_t side;
        assert(cr_stock_kdk_offset(&roads[0].axis, -5, &side));
        assert(cr_stock_kdk_trim(&side, prepared.roads[0].cut_start[CR_STOCK_KDK_INNER_LEFT], 0));
        assert(side.count == 4 && fabsf(side.points[0].x - 5) < 1e-5f && side.points[0].y == 5);
    }
    assert(fabsf(5 * prepared.roads[0].cut_start[CR_STOCK_KDK_OUTER_LEFT] -
                 7 * prepared.roads[0].cut_start[CR_STOCK_KDK_INNER_LEFT]) > 1e-4f);
    assert(cr_stock_kdk_build(doc, &prepared, &mesh) && mesh.count == 40);
    roads[0].road_class = 0;
    roads[1].road_class = 3;
    roads[2].road_class = 6;
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared));
    assert(prepared.central_contour.count == 3);
    assert(prepared.roads[2].cut_start[CR_STOCK_KDK_INNER_LEFT] < 0);
    assert(prepared.roads[0].cut_start[CR_STOCK_KDK_INNER_RIGHT] > 0);
    /* Multiple side intersections need continuation/topology decisions. A
     * locally smooth returning axis must not silently pick one crossing. */
    axes();
    roads[0].axis.count = 31;
    for (i = 0; i < roads[0].axis.count; ++i) {
        double angle = (double)i * 3.14159265358979323846 / 12;
        roads[0].axis.points[i] =
            (cr_stock_kdk_point_t){(float)(40 * sin(angle)), (float)(40 * (1 - cos(angle))), 0};
    }
    rejected(doc, 3);
    axes();
    roads[0].axis.count = 1;
    rejected(doc, 3);
    axes();
    roads[0].axis.count = CR_STOCK_KDK_MAX_POINTS + 1;
    rejected(doc, 3);
    axes();
    assert(cr_stock_kdk_prepare(doc, roads, 4, &prepared));
    assert(prepared.central_contour.count == 4 && cr_stock_kdk_build(doc, &prepared, &mesh) &&
           mesh.count == 28);
    assert(cr_stock_kdk_prepare(doc, roads, 2, &prepared));
    assert(prepared.central_contour.count == 2);
    assert(cr_stock_kdk_build(doc, &prepared, &mesh) && mesh.count == 12);
    rejected(doc, 1);
    rejected(doc, CR_STOCK_KDK_MAX_ROADS + 1);
    axes();
    roads[1] = roads[0];
    rejected(doc, 3);
    axes();
    roads[1].axis.points[1].x = 100;
    roads[1].axis.points[1].y = 100;
    roads[2].axis.points[1].x = 0;
    roads[2].axis.points[1].y = 100;
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared));
    assert(cr_stock_kdk_build(doc, &prepared, &mesh));
    axes();
    roads[0].axis.points[1] = (cr_stock_kdk_point_t){45, -80, 0};
    roads[1].axis.points[1] = (cr_stock_kdk_point_t){-60, 120, 0};
    roads[2].axis.points[1] = (cr_stock_kdk_point_t){25, 15, 0};
    assert(cr_stock_kdk_prepare(doc, roads, 3, &prepared));
    assert(prepared.central_contour.count == 3);
    assert(prepared.roads[0].cut_start[CR_STOCK_KDK_INNER_RIGHT] < 0);
    assert(prepared.roads[1].cut_start[CR_STOCK_KDK_INNER_LEFT] < 0);
    assert(cr_stock_kdk_build(doc, &prepared, &mesh) && mesh.count == 20);
    axes();
    roads[0].axis.points[1].x = 1;
    rejected(doc, 3);
    axes();
    roads[0].axis.points[1].z = 1;
    rejected(doc, 3);
    axes();
    roads[0].axis.points[1].x = NAN;
    rejected(doc, 3);
    axes();
    roads[0].road_class = 7;
    rejected(doc, 3);
    axes();
    roads[0].axis.points[0].x = 1;
    rejected(doc, 3);
    axes();
    rejected(NULL, 3);
    for (i = 0; i < doc->count; ++i) {
        if (!strcmp(doc->entries[i].name, "ConsiderLaneNumberForStreetWidth")) {
            doc->entries[i].numbers[0] = 1;
        }
    }
    rejected(doc, 3); /* Directional-lane metadata is outside this input model. */
    cr_stock_kdk_free(doc);
    return 0;
}
