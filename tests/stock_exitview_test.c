#include "../src/maneuver_render/stock_exitview.h"
#include "../src/maneuver_render/stock_kdk_arrow.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
int main(void) {
    cr_stock_blob_t blob;
    cr_stock_kdk_t *doc;
    cr_stock_exitview_metrics_t metrics;
    assert(cr_stock_resource_read(
        "local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview",
        "exitviewconfig_210x153.evx", &blob));
    assert(cr_stock_kdk_parse(blob.data, blob.size, &doc));
    assert(cr_stock_exitview_metrics(doc, &metrics));
    assert(metrics.pitch == 21.5f && metrics.half_width == 32.25f);
    /* Independent actual EVX config -> producer -> clip values, not the former
     * manually selected virtual-false branch. */
    assert(fabsf(metrics.shaft_end - 138.1883544921875f) < .0001f);
    assert(fabsf(metrics.tip_end - 163.59536743164062f) < .0001f);
    static cr_stock_kdk_arrow_t mesh;
    cr_stock_kdk_path_t body = {0};
    body.count = 2;
    body.points[1].y = metrics.shaft_end;
    cr_stock_kdk_point_t tip = {0, metrics.tip_end, 0};
    assert(cr_stock_arrow_from_parameters(&body, &tip, 6.5f, 14, 3, .3f, 0x61b2f0, &mesh));
    float bottom = INFINITY, top = -INFINITY;
    for (size_t i = 0; i < mesh.vertex_count; ++i) {
        bottom = fminf(bottom, mesh.vertices[i].z);
        top = fmaxf(top, mesh.vertices[i].z);
    }
    assert(bottom == 0 && fabsf(top - 3.3f) < .00001f);
    static cr_stock_exit_scene_t scene;
    for (unsigned lanes = 1; lanes <= 8; ++lanes) {
        for (unsigned mask = 1; mask < (1u << lanes); ++mask) {
            assert(cr_stock_exitview_compile(doc, lanes, mask, 328, 153, &scene));
            assert(scene.count == lanes && scene.quad_count == 2 * lanes + 1);
            assert(fabsf(scene.quads[0].xyz[0] + 8.25f) < .00001f);
            assert(fabsf(scene.arrows[lanes - 1].tip.x - (lanes - 1) * 21.5f) < .00001f);
        }
    }
    assert(!cr_stock_exitview_compile(doc, 3, 8, 328, 153, &scene));
    cr_stock_kdk_camera_t camera, shifted;
    assert(cr_stock_exitview_camera(doc, 0, 210, 153, &camera));
    assert(cr_stock_exitview_camera(doc, 21.5f, 210, 153, &shifted));
    assert(camera.view[12] == 0 && fabsf(shifted.view[12] + 21.5f) < .00001f);
    assert(fabsf(camera.projection[10] + 1040.f / 960) < .000001f);
    assert(!cr_stock_exitview_camera(doc, NAN, 210, 153, &shifted));
    /* Independent actual OEM viewport-notification vector, 328x153. */
    assert(cr_stock_exitview_camera(doc, 0, 328, 153, &camera));
    assert(fabsf(camera.projection[0] - 2.1040802001953125f) < .000001f);
    assert(fabsf(camera.projection[5] - 4.510708332061768f) < .000001f);
    assert(cr_stock_exitview_camera(doc, 0, 656, 306, &shifted));
    assert(camera.projection[0] == shifted.projection[0]);
    float c;
    const float all[] = {-3, 0, 2.1f}, preferred[] = {0};
    assert(cr_stock_exitview_center(preferred, 1, all, 3, 2, &c) &&
           fabsf(c + .9000000953674316f) < .000001f);
    const float wide[] = {0, 1, 2, 3}, left[] = {0}, right[] = {3};
    assert(cr_stock_exitview_center(left, 1, wide, 4, 2, &c) && c == 1);
    assert(cr_stock_exitview_center(right, 1, wide, 4, 2, &c) && c == 2);
    assert(cr_stock_exitview_center(NULL, 0, wide, 4, 2, &c) && c == 1.5f);
    assert(cr_stock_exitview_center(NULL, 0, NULL, 0, 2, &c) && c == 0);
    const float duplicates[] = {0, 0};
    assert(!cr_stock_exitview_center(NULL, 0, duplicates, 2, 2, &c));
    assert(!cr_stock_exitview_center(right, 1, left, 1, 2, &c));
    assert(!cr_stock_exitview_center(NULL, 0, wide, 4, NAN, &c));
    cr_stock_kdk_free(doc);
    cr_stock_blob_free(&blob);
    puts("ExitView: native cubic arrow placement, lane pitch and camera centering vectors passed");
    return 0;
}
