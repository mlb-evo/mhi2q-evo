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
int main(void) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_kdk_path_t path, saved;
    float width, outer;
    size_t i;
    unsigned road_faces = 0, border_faces = 0;
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    assert(cr_stock_kdk_width(doc, 4, 8, &width, &outer) && width == 10 && outer == 14);
    for (i = 0; i < doc->count; ++i) {
        if (!strcmp(doc->entries[i].name, "ConsiderLaneNumberForStreetWidth")) {
            doc->entries[i].numbers[0] = 1;
        }
    }
    assert(cr_stock_kdk_width(doc, 4, 3, &width, &outer) && width == 31 && outer == 35);
    for (i = 0; i < doc->count; ++i) {
        if (!strcmp(doc->entries[i].name, "ConsiderLaneNumberForStreetWidth")) {
            doc->entries[i].numbers[0] = 0;
        }
    }
    for (i = 0; i < doc->count; ++i) {
        if (!strcmp(doc->entries[i].name, "LaneWidth")) {
            doc->entries[i].numbers[4] = -1;
        }
    }
    assert(!cr_stock_kdk_width(doc, 4, 1, &width, &outer) && width == 0 && outer == 0);
    for (i = 0; i < doc->count; ++i) {
        if (!strcmp(doc->entries[i].name, "LaneWidth")) {
            doc->entries[i].numbers[4] = 10;
        }
    }
    assert(!cr_stock_kdk_width(doc, 7, 1, &width, &outer) && width == 0 && outer == 0);
    memset(&path, 0, sizeof(path));
    path.count = 5;
    path.points[0] = (cr_stock_kdk_point_t){0, 0, 0};
    path.points[1] = (cr_stock_kdk_point_t){0, 10, 10};
    path.points[2] = (cr_stock_kdk_point_t){0, 20, 20};
    path.points[3] = (cr_stock_kdk_point_t){20, 20, 40};
    path.points[4] = (cr_stock_kdk_point_t){40, 20, 60};
    assert(cr_stock_kdk_trim(&path, .25f, .5f));
    assert(path.count == 3 && path.points[0].x == 0 && path.points[0].y == 15 &&
           path.points[0].z == 15);
    assert(path.points[2].x == 10 && path.points[2].y == 20 && path.points[2].z == 30);
    saved = path;
    assert(!cr_stock_kdk_trim(&path, .5f, .5f) && !memcmp(&path, &saved, sizeof(path)));
    assert(!cr_stock_kdk_trim(&path, NAN, 0) && !memcmp(&path, &saved, sizeof(path)));
    assert(!cr_stock_kdk_trim(&path, 1.1f, 0) && !memcmp(&path, &saved, sizeof(path)));
    {
        cr_stock_kdk_path_t extension = {0};
        extension.count = 2;
        extension.points[1] = (cr_stock_kdk_point_t){0, 10, 10};
        assert(cr_stock_kdk_trim(&extension, -.25f, -.5f));
        assert(extension.points[0].y == -2.5f && extension.points[0].z == -2.5f);
        assert(extension.points[1].y == 15 && extension.points[1].z == 15);
    }
    path.points[1] = path.points[0];
    saved = path;
    assert(!cr_stock_kdk_trim(&path, 0, 0) && !memcmp(&path, &saved, sizeof(path)));
    prepared.central_class = 4;
    prepared.central_contour.count = 4;
    prepared.central_contour.points[0] = (cr_stock_kdk_point_t){5, 5, 0};
    prepared.central_contour.points[1] = (cr_stock_kdk_point_t){-5, 5, 0};
    prepared.central_contour.points[2] = prepared.central_contour.points[3] =
        (cr_stock_kdk_point_t){0, -5, 0};
    prepared.road_count = 3;
    for (i = 0; i < 3; ++i) {
        prepared.roads[i].axis.count = 2;
        prepared.roads[i].road_class = 4;
        prepared.roads[i].lane_count = 8;
    }
    prepared.roads[0].axis.points[1].x = 100;
    prepared.roads[1].axis.points[1].y = 100;
    prepared.roads[2].axis.points[1].x = -100;
    prepared.roads[0].cut_start[0] = prepared.roads[1].cut_start[0] = .05f;
    prepared.roads[0].cut_start[2] = prepared.roads[1].cut_start[2] = .07f;
    prepared.roads[1].cut_start[1] = prepared.roads[2].cut_start[1] = .05f;
    prepared.roads[1].cut_start[3] = prepared.roads[2].cut_start[3] = .07f;
    assert(cr_stock_kdk_build(doc, &prepared, &mesh) && mesh.count == 22);
    for (i = 0; i < mesh.count; ++i) {
        if (mesh.triangles[i].color == 0x123456) {
            ++road_faces;
        } else {
            assert(mesh.triangles[i].color == 0xaabbcc);
            ++border_faces;
        }
    }
    assert(road_faces == 10 && border_faces == 12);
    prepared.roads[0].road_class = 7;
    assert(!cr_stock_kdk_build(doc, &prepared, &mesh) && mesh.count == 0);
    prepared.roads[0].road_class = 4;
    prepared.roads[0].axis.points[1].z = 1;
    assert(!cr_stock_kdk_build(doc, &prepared, &mesh) && mesh.count == 0);
    assert(!cr_stock_kdk_build(NULL, &prepared, &mesh) && mesh.count == 0);
    memset(&path, 0, sizeof(path));
    path.count = 3;
    path.points[1] = (cr_stock_kdk_point_t){0, 50, 0};
    path.points[2] = (cr_stock_kdk_point_t){25, 75, 0};
    assert(cr_stock_kdk_road_mesh(doc, &path, 4, 3, &mesh) && mesh.count == 12);
    road_faces = border_faces = 0;
    for (i = 0; i < mesh.count; ++i) {
        if (mesh.triangles[i].color == 0x123456) {
            ++road_faces;
        } else {
            assert(mesh.triangles[i].color == 0xaabbcc);
            ++border_faces;
        }
    }
    assert(road_faces == 4 && border_faces == 8);
    path.points[2].z = 1;
    assert(!cr_stock_kdk_road_mesh(doc, &path, 4, 3, &mesh) && mesh.count == 0);
    path.count = CR_STOCK_KDK_MAX_POINTS;
    for (i = 0; i < path.count; ++i) {
        path.points[i] = (cr_stock_kdk_point_t){0, (float)i * 10, 0};
    }
    assert(!cr_stock_kdk_road_mesh(doc, &path, 4, 3, &mesh) && mesh.count == 0);
    cr_stock_kdk_free(doc);
    return 0;
}
