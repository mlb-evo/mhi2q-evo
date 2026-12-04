/* Numeric host adapter: JSON stdout is query data, never diagnostic logging. */
#include "../../src/maneuver_render/stock_psf.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    if (argc != 5) {
        return 2;
    }
    char *end;
    errno = 0;
    long lat = strtol(argv[2], &end, 10);
    if (errno || *end || lat < INT32_MIN || lat > INT32_MAX) {
        return 2;
    }
    long lon = strtol(argv[3], &end, 10);
    if (errno || *end || lon < INT32_MIN || lon > INT32_MAX) {
        return 2;
    }
    double distance = strtod(argv[4], &end);
    if (errno || *end) {
        return 2;
    }
    cr_stock_psf_t *p = cr_stock_psf_open(argv[1]);
    if (!p) {
        return 3;
    }
    struct cp_nav_fix fix = {1, 1, (int32_t)lat, (int32_t)lon, 0, 5000, 1};
    cr_stock_psf_area_t area;
    if (!cr_stock_psf_query(p, &fix, distance, &area)) {
        cr_stock_psf_close(p);
        return 4;
    }
    printf("{\"origin_psf\":[%d,%d],\"ground_scale\":%.17g,\"bounds_m\":[%.17g,%.17g,%.17g,%.17g],"
           "\"edges\":[",
           area.origin_x, area.origin_y, area.ground_scale, area.graph.bounds[0],
           area.graph.bounds[1], area.graph.bounds[2], area.graph.bounds[3]);
    for (size_t i = 0; i < area.graph.count; ++i) {
        const cr_map_edge_t *e = area.edges + i;
        printf("%s{\"edge_id\":%u,\"node_ids\":[%u,%u],\"road_class\":%u,\"points_m\":[",
               i ? "," : "", e->id, e->nodes[0], e->nodes[1], e->road_class);
        for (size_t j = 0; j < e->count; ++j) {
            printf("%s[%.17g,%.17g]", j ? "," : "", e->points[j].x, e->points[j].y);
        }
        printf("]}");
    }
    printf("]}\n");
    cr_stock_psf_area_free(&area);
    cr_stock_psf_close(p);
    return 0;
}
