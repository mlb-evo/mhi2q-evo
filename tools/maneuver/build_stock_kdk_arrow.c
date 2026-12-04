/* Host adapter: stdin/stdout carry selected-route geometry, not diagnostics. */
#include "../../src/maneuver_render/stock_kdk_arrow.h"
#include <stdio.h>
static cr_stock_kdk_road_t roads[CR_STOCK_KDK_MAX_ROADS];
static cr_stock_kdk_arrow_t arrow;
static void point(cr_stock_kdk_point_t p) {
    printf("[%.9g,%.9g,%.9g]", (double)p.x, (double)p.y, (double)p.z);
}
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    unsigned count, entrance, exit;
    size_t i, j;
    if (argc != 2 || !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    if (scanf("%u%u%u", &count, &entrance, &exit) != 3 || count > CR_STOCK_KDK_MAX_ROADS) {
        goto fail;
    }
    for (i = 0; i < count; ++i) {
        unsigned n;
        if (scanf("%u%u%u", &roads[i].road_class, &roads[i].lane_count, &n) != 3 ||
            n > CR_STOCK_KDK_MAX_POINTS) {
            goto fail;
        }
        roads[i].axis.count = n;
        for (j = 0; j < n; ++j) {
            cr_stock_kdk_point_t *p = roads[i].axis.points + j;
            if (scanf("%f%f%f", &p->x, &p->y, &p->z) != 3) {
                goto fail;
            }
        }
    }
    if (!cr_stock_kdk_arrow_build(doc, 1, roads, count, entrance, exit, &arrow)) {
        goto fail;
    }
    printf("{\"body\":[");
    for (i = 0; i < arrow.body.count; ++i) {
        if (i) {
            putchar(',');
        }
        point(arrow.body.points[i]);
    }
    printf("],\"tip\":");
    point(arrow.tip);
    printf(",\"top\":[");
    for (i = 0; i < arrow.top_count; ++i) {
        if (i) {
            putchar(',');
        }
        point(arrow.top[i]);
    }
    printf("],\"vertices\":[");
    for (i = 0; i < arrow.vertex_count; ++i) {
        if (i) {
            putchar(',');
        }
        point(arrow.vertices[i]);
    }
    printf("],\"normals\":[");
    for (i = 0; i < arrow.vertex_count; ++i) {
        if (i) {
            putchar(',');
        }
        point(arrow.normals[i]);
    }
    printf("],\"indices\":[");
    for (i = 0; i < arrow.index_count; ++i) {
        if (i) {
            putchar(',');
        }
        printf("%u", (unsigned)arrow.indices[i]);
    }
    printf("],\"triangles\":[");
    for (i = 0; i < arrow.index_count; i += 3) {
        if (i) {
            putchar(',');
        }
        printf("{\"color\":%lu,\"p\":[", (unsigned long)arrow.color);
        for (j = 0; j < 3; ++j) {
            if (j) {
                putchar(',');
            }
            point(arrow.vertices[arrow.indices[i + j]]);
        }
        printf("]}");
    }
    printf("]}\n");
    cr_stock_kdk_free(doc);
    return 0;
fail:
    cr_stock_kdk_free(doc);
    return 1;
}
