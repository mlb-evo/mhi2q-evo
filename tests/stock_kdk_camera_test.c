#include "../src/maneuver_render/stock_kdk_camera.h"
#include <assert.h>
#include <math.h>
#include <string.h>
static const char xml[] =
    "<ExitViewConfig><position name='CameraPosition' x='0' y='-430' z='300'/>"
    "<position name='CameraTarget' x='0' y='0' z='0'/>"
    "<size name='CameraAngle' value='27'/><float name='CameraScale' value='1'/>"
    "<float name='CameraNearD' value='10'/><float name='CameraFarD' value='1025'/>"
    "</ExitViewConfig>";
static float dot_row(const float *m, unsigned row, const float *v) {
    return m[row] * v[0] + m[4 + row] * v[1] + m[8 + row] * v[2] + m[12 + row];
}
static void zero(const cr_stock_kdk_camera_t *camera) {
    cr_stock_kdk_camera_t empty;
    memset(&empty, 0, sizeof(empty));
    assert(memcmp(camera, &empty, sizeof(empty)) == 0);
}
int main(void) {
    const float up[] = {0, 0, 1}, eye[] = {0, -430, 300}, target[] = {0, 0, 0};
    const float bad[] = {0, NAN, 1};
    cr_stock_kdk_t *doc = NULL;
    cr_stock_kdk_camera_t camera;
    size_t i;
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    assert(cr_stock_kdk_camera_build(doc, up, 328, 181, &camera));
    for (i = 0; i < 3; ++i) {
        assert(fabsf(dot_row(camera.view, i, eye)) < 1e-4f);
    }
    assert(fabsf(camera.projection[0] - 2.29853463f) < 1e-6f);
    assert(fabsf(camera.projection[5] - 4.16530037f) < 1e-6f);
    assert(fabsf(dot_row(camera.view_projection, 0, target)) < 1e-4f);
    assert(fabsf(dot_row(camera.view_projection, 1, target)) < 1e-4f);
    assert(dot_row(camera.view_projection, 3, target) > 0);
    {
        cr_stock_camera_pose_t pose = {{0, -430, 300}, {0, 0, 0}, .4f};
        cr_stock_kdk_camera_t scaled;
        assert(cr_stock_kdk_camera_build_pose(doc, &pose, up, 328, 181, &scaled));
        assert(fabsf(scaled.projection[0] - camera.projection[0] * .4f) < 1e-6f);
        assert(fabsf(scaled.projection[5] - camera.projection[5] * .4f) < 1e-6f);
        assert(scaled.projection[10] == camera.projection[10]);
        assert(scaled.projection[14] == camera.projection[14]);
        assert(!memcmp(scaled.view, camera.view, sizeof(scaled.view)));
        assert(!memcmp(scaled.normal, camera.normal, sizeof(scaled.normal)));
        pose.scale = 1.5f;
        assert(cr_stock_kdk_camera_build_pose(doc, &pose, up, 328, 181, &scaled));
        assert(fabsf(scaled.projection[0] - camera.projection[0] * 1.5f) < 1e-6f);
        pose.scale = NAN;
        assert(!cr_stock_kdk_camera_build_pose(doc, &pose, up, 328, 181, &scaled));
        zero(&scaled);
        pose.scale = -1;
        assert(!cr_stock_kdk_camera_build_pose(doc, &pose, up, 328, 181, &scaled));
        zero(&scaled);
    }
    /* The live coordinate bridge must preserve the original camera rays and
     * eye-space distances, including yaw/pan through the presentation engine. */
    {
        const float scale = 42 / .182f;
        const float source[3] = {17, 35, 4};
        float clip[16], view[16], settled[16], pose_view[16];
        float point[3] = {source[0] / scale, source[2] / scale, source[1] / scale};
        float expected_w = dot_row(camera.view_projection, 3, source);
        unsigned step, row;
        assert(cr_stock_kdk_camera_pose(doc, scale, 328.f / 181, 0, 0, 0, 0, settled, view));
        for (row = 0; row < 4; ++row) {
            assert(fabsf(dot_row(settled, row, point) * scale -
                         dot_row(camera.view_projection, row, source)) < .0003f);
        }
        for (step = 0; step <= 16; ++step) {
            float yaw = step * .392699081698724f, c = cosf(yaw), sn = sinf(yaw);
            float p[3] = {.3f + c * point[0] - sn * point[2], point[1],
                          -.2f + sn * point[0] + c * point[2]};
            assert(cr_stock_kdk_camera_pose(doc, scale, 328.f / 181, .3f, -.2f, yaw, 0, clip,
                                            pose_view));
            for (row = 0; row < 4; ++row) {
                assert(fabsf(dot_row(clip, row, p) - dot_row(settled, row, point)) < 2e-6f);
            }
            assert(cr_stock_kdk_camera_pose(doc, scale, 328.f / 181, 0, 0, yaw, step / 16.f, clip,
                                            pose_view));
            assert(dot_row(clip, 3, point) > expected_w / scale * .5f);
        }
        assert(!cr_stock_kdk_camera_pose(doc, 0, 1, 0, 0, 0, 0, clip, view));
        assert(!cr_stock_kdk_camera_pose(doc, scale, 0, 0, 0, 0, 0, clip, view));
        assert(!cr_stock_kdk_camera_pose(doc, scale, 1, NAN, 0, 0, 0, clip, view));
        assert(!cr_stock_kdk_camera_pose(doc, scale, 1, 0, 0, 0, -1, clip, view));
        assert(!cr_stock_kdk_camera_pose(doc, scale, 1, 0, 0, 0, 0, clip, clip));
    }
    {
        cr_stock_camera_pose_t vertical = {{0, 0, 300}, {0, 0, 0}, 1};
        /* True parallel up/forward remains invalid. Near-parallel is native-valid. */
        assert(!cr_stock_kdk_camera_build_pose(doc, &vertical, up, 328, 181, &camera));
        zero(&camera);
        cr_stock_camera_pose_t near_vertical = {
            {-19.6153641f, -190.384598f, 524.309082f}, {-19.6153965f, -190.384628f, 0}, 1};
        const float native_view[16] = {-.685364664f,
                                       -.728199959f,
                                       6.18431528e-8f,
                                       0,
                                       .728199959f,
                                       -.685364664f,
                                       5.82053197e-8f,
                                       0,
                                       0,
                                       8.49260502e-8f,
                                       1,
                                       0,
                                       125.194382f,
                                       -144.766830f,
                                       -524.309082f,
                                       1};
        assert(cr_stock_kdk_camera_build_pose(doc, &near_vertical, up, 328, 181, &camera));
        for (i = 0; i < 16; ++i) {
            assert(fabsf(camera.view[i] - native_view[i]) < .0001f);
        }
    }
    assert(!cr_stock_kdk_camera_build(doc, bad, 328, 181, &camera));
    zero(&camera);
    assert(!cr_stock_kdk_camera_build(doc, bad, 328, 181, &camera));
    zero(&camera);
    assert(!cr_stock_kdk_camera_build(doc, up, 0, 181, &camera));
    zero(&camera);
    assert(!cr_stock_kdk_camera_build(NULL, up, 328, 181, &camera));
    zero(&camera);
    for (i = 0; i < doc->count; ++i) {
        cr_stock_kdk_entry_t *e = &doc->entries[i];
        float saved = e->numbers[0];
        if (e->type == CR_STOCK_POSITION) {
            continue;
        }
        e->numbers[0] = !strcmp(e->name, "CameraFarD") ? 1 : 0;
        assert(!cr_stock_kdk_camera_build(doc, up, 328, 181, &camera));
        zero(&camera);
        e->numbers[0] = saved;
    }
    for (i = 0; i < doc->count; ++i) {
        cr_stock_kdk_entry_t *e = &doc->entries[i];
        float saved = e->numbers[0];
        cr_stock_kdk_type_t type = e->type;
        e->numbers[0] = INFINITY;
        assert(!cr_stock_kdk_camera_build(doc, up, 328, 181, &camera));
        zero(&camera);
        e->numbers[0] = saved;
        e->type = CR_STOCK_BOOL;
        assert(!cr_stock_kdk_camera_build(doc, up, 328, 181, &camera));
        zero(&camera);
        e->type = type;
    }
    assert(!cr_stock_kdk_camera_build(doc, NULL, 328, 181, &camera));
    zero(&camera);
    assert(!cr_stock_kdk_camera_build(doc, up, 328, 181, NULL));
    cr_stock_kdk_free(doc);
    return 0;
}
