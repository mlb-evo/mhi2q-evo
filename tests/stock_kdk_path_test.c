#include "../src/maneuver_render/stock_kdk_geometry.h"
#include <assert.h>
#include <math.h>
#include <string.h>
static cr_stock_kdk_path_t axis, left, right;
static cr_stock_kdk_mesh_t mesh;
static void reset(void) {
    memset(&axis, 0, sizeof(axis));
    axis.count = 3;
    axis.points[1] = (cr_stock_kdk_point_t){0, 50, 0};
    axis.points[2] = (cr_stock_kdk_point_t){25, 75, 0};
}
int main(void) {
    size_t i;
    float area = 0;
    reset();
    assert(cr_stock_kdk_offset(&axis, -2, &left) && left.count == 3);
    assert(fabsf(left.points[1].x + 2) < 1e-5f);
    assert(fabsf(left.points[1].y - (50 + 2 * (sqrtf(2) - 1))) < 1e-5f);
    assert(fabsf(left.points[2].x - (25 - sqrtf(2))) < 1e-5f);
    assert(cr_stock_kdk_offset(&axis, 2, &right) && right.count == 3);
    assert(cr_stock_kdk_strip(&left, &right, 0x123456, &mesh) && mesh.count == 4);
    for (i = 0; i < mesh.count; ++i) {
        assert(mesh.triangles[i].color == 0x123456);
    }
    /* Independent seven-vertex sharp boundary: exercise unequal counts without
     * claiming support for recovering that sharp offset from an axis. */
    left.count = 4;
    left.points[0] = (cr_stock_kdk_point_t){-5.5f, 0, 0};
    left.points[1] = (cr_stock_kdk_point_t){-5.5f, 50, 0};
    left.points[2] = (cr_stock_kdk_point_t){-5.5f, 55.5f, 0};
    left.points[3] = (cr_stock_kdk_point_t){60, 55.5f, 0};
    right.count = 3;
    right.points[0] = (cr_stock_kdk_point_t){5.5f, 0, 0};
    right.points[1] = (cr_stock_kdk_point_t){5.5f, 44.5f, 0};
    right.points[2] = (cr_stock_kdk_point_t){60, 44.5f, 0};
    assert(cr_stock_kdk_strip(&left, &right, 0xaabbcc, &mesh) && mesh.count == 5);
    for (i = 0; i < mesh.count; ++i) {
        cr_stock_kdk_triangle_t *t = mesh.triangles + i;
        float a = (t->p[1].x - t->p[0].x) * (t->p[2].y - t->p[0].y) -
                  (t->p[1].y - t->p[0].y) * (t->p[2].x - t->p[0].x);
        assert(a > 0);
        area += a * .5f;
    }
    assert(fabsf(area - 1210) < 1e-3f);
    right.points[0].z = 1;
    assert(!cr_stock_kdk_strip(&left, &right, 0, &mesh) && mesh.count == 0);
    right.points[0].z = 0;
    right.count = 1;
    assert(!cr_stock_kdk_strip(&left, &right, 0, &mesh) && mesh.count == 0);
    reset();
    axis.points[2] = (cr_stock_kdk_point_t){50, 50, 0};
    assert(!cr_stock_kdk_offset(&axis, 2, &left) && left.count == 0);
    reset();
    axis.points[1] = axis.points[0];
    assert(!cr_stock_kdk_offset(&axis, 2, &left) && left.count == 0);
    reset();
    axis.points[2].z = 1;
    assert(!cr_stock_kdk_offset(&axis, 2, &left) && left.count == 0);
    reset();
    axis.points[2].x = NAN;
    assert(!cr_stock_kdk_offset(&axis, 2, &left) && left.count == 0);
    reset();
    assert(!cr_stock_kdk_offset(&axis, INFINITY, &left) && left.count == 0);
    reset();
    assert(!cr_stock_kdk_offset(&axis, 2, &axis) && axis.count == 3);
    reset();
    assert(cr_stock_kdk_offset(&axis, 0, &left));
    assert(left.count == axis.count);
    for (i = 0; i < axis.count; ++i) {
        assert(fabsf(axis.points[i].x - left.points[i].x) < 1e-5f);
        assert(fabsf(axis.points[i].y - left.points[i].y) < 1e-5f);
    }
    return 0;
}
