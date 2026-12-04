#include "../src/maneuver_render/stock_path_trim.h"
#include <assert.h>
#include <math.h>
int main(void) {
    cr_stock_kdk_point_t points[] = {{0, 0, 0}, {3, 4, 100}, {9, 12, 500}};
    size_t count = 3;
    /* Saved-ARM arithmetic: Z participates in interpolation, never in length. */
    assert(cr_stock_path_trim_front(points, &count, 2.5f) && count == 3);
    assert(points[0].x == 1.5f && points[0].y == 2 && points[0].z == 50);
    assert(cr_stock_path_trim_back(points, &count, 5) && count == 3);
    assert(points[2].x == 6 && points[2].y == 8 && points[2].z == 300);
    assert(cr_stock_path_trim_front(points, &count, 100) && count == 1);
    assert(points[0].x == 6 && points[0].y == 8 && points[0].z == 300);
    assert(cr_stock_path_trim_back(points, &count, 100) && count == 1);
    assert(cr_stock_path_trim_front(points, &count, -1) && count == 1);
    assert(!cr_stock_path_trim_front(NULL, &count, 1));
    assert(!cr_stock_path_trim_back(points, NULL, 1));
    assert(!cr_stock_path_trim_front(points, &count, NAN));
    points[0].x = INFINITY;
    assert(!cr_stock_path_trim_back(points, &count, 1));
    return 0;
}
