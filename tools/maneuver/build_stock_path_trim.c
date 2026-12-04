/* Host fixture adapter; stdout is JSON data, not diagnostics. */
#include "../../src/maneuver_render/stock_path_trim.h"
#include <stdio.h>
int main(void) {
    cr_stock_kdk_point_t points[CR_STOCK_KDK_MAX_POINTS];
    size_t count, i;
    float distance;
    int front;
    if (scanf("%d%f%zu", &front, &distance, &count) != 3 || count > CR_STOCK_KDK_MAX_POINTS) {
        return 1;
    }
    for (i = 0; i < count; ++i) {
        if (scanf("%f%f%f", &points[i].x, &points[i].y, &points[i].z) != 3) {
            return 1;
        }
    }
    if (!(front ? cr_stock_path_trim_front(points, &count, distance)
                : cr_stock_path_trim_back(points, &count, distance))) {
        return 2;
    }
    putchar('[');
    for (i = 0; i < count; ++i) {
        printf("%s[%.9g,%.9g,%.9g]", i ? "," : "", (double)points[i].x, (double)points[i].y,
               (double)points[i].z);
    }
    puts("]");
    return 0;
}
