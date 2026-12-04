/* Numeric fixture input, JSON output; host only. */
#include "research/stock_camera_anchor.h"
#include <inttypes.h>
#include <stdio.h>
int main(void) {
    cr_research_maneuver_area_t area;
    float matrix[16], points[4][3];
    if (scanf("%lf %lf %" SCNd32 " %" SCNd32 " %" SCNd32 " %" SCNd32, &area.origin[0],
              &area.origin[1], &area.first[0], &area.first[1], &area.second[0],
              &area.second[1]) != 6) {
        return 1;
    }
    for (unsigned i = 0; i < 16; ++i) {
        if (scanf("%f", &matrix[i]) != 1) {
            return 1;
        }
    }
    if (!cr_research_camera_area_points(&area, matrix, points)) {
        return 2;
    }
    putchar('[');
    for (unsigned i = 0; i < 4; ++i) {
        printf("%s[%.9g,%.9g,%.9g]", i ? "," : "", (double)points[i][0], (double)points[i][1],
               (double)points[i][2]);
    }
    puts("]");
    return 0;
}
