/* Host geometry adapter: stdin/stdout carry axis/mesh data, not diagnostics. */
#include "../../src/maneuver_render/stock_kdk_geometry.h"
#include <stdio.h>
static cr_stock_kdk_path_t axis, sides[CR_STOCK_KDK_SIDE_COUNT];
static cr_stock_kdk_mesh_t surface, outer, mesh;
static void path_json(const cr_stock_kdk_path_t *path) {
    size_t i;
    putchar('[');
    for (i = 0; i < path->count; ++i) {
        cr_stock_kdk_point_t p = path->points[i];
        if (i) {
            putchar(',');
        }
        printf("[%.9g,%.9g,%.9g]", (double)p.x, (double)p.y, (double)p.z);
    }
    putchar(']');
}
static void mesh_json(const cr_stock_kdk_mesh_t *result) {
    size_t i, j;
    putchar('[');
    for (i = 0; i < result->count; ++i) {
        const cr_stock_kdk_triangle_t *t = result->triangles + i;
        if (i) {
            putchar(',');
        }
        printf("{\"color\":%lu,\"p\":[", (unsigned long)t->color);
        for (j = 0; j < 3; ++j) {
            if (j) {
                putchar(',');
            }
            printf("[%.9g,%.9g,%.9g]", (double)t->p[j].x, (double)t->p[j].y, (double)t->p[j].z);
        }
        printf("]}");
    }
    putchar(']');
}
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    unsigned road_class, lanes, count;
    float width, with_border;
    size_t i;
    if (argc != 2 || !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    if (scanf("%u%u%u", &road_class, &lanes, &count) != 3 || count > CR_STOCK_KDK_MAX_POINTS) {
        goto fail;
    }
    axis.count = count;
    for (i = 0; i < count; ++i) {
        if (scanf("%f%f%f", &axis.points[i].x, &axis.points[i].y, &axis.points[i].z) != 3) {
            goto fail;
        }
    }
    if (!cr_stock_kdk_width(doc, road_class, lanes, &width, &with_border)) {
        goto fail;
    }
    for (i = 0; i < CR_STOCK_KDK_SIDE_COUNT; ++i) {
        float offset = (i < 2 ? width : with_border) * .5f * (i % 2 ? 1 : -1);
        if (!cr_stock_kdk_offset(&axis, offset, sides + i)) {
            goto fail;
        }
    }
    if (!cr_stock_kdk_strip(sides, sides + 1, 0, &surface) ||
        !cr_stock_kdk_strip(sides + 2, sides + 3, 0, &outer) ||
        !cr_stock_kdk_road_mesh(doc, &axis, road_class, lanes, &mesh)) {
        goto fail;
    }
    printf("{\"sides\":[");
    for (i = 0; i < CR_STOCK_KDK_SIDE_COUNT; ++i) {
        if (i) {
            putchar(',');
        }
        path_json(sides + i);
    }
    printf("],\"surface\":");
    mesh_json(&surface);
    printf(",\"outer\":");
    mesh_json(&outer);
    printf(",\"triangles\":");
    mesh_json(&mesh);
    printf("}\n");
    cr_stock_kdk_free(doc);
    return 0;
fail:
    cr_stock_kdk_free(doc);
    return 1;
}
