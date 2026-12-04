/* Host adapter. stdin/stdout are scene/mesh data, not diagnostic logging. */
#include "../../src/maneuver_render/stock_kdk_geometry.h"
#include <stdio.h>
static cr_stock_kdk_prepared_t input;
static cr_stock_kdk_road_t axes[CR_STOCK_KDK_MAX_ROADS];
static cr_stock_kdk_mesh_t mesh;
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    unsigned roads;
    size_t i, j;
    if (argc != 2 || !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    if (scanf("%u", &roads) != 1 || roads > CR_STOCK_KDK_MAX_ROADS) {
        goto fail;
    }
    for (i = 0; i < roads; ++i) {
        cr_stock_kdk_road_t *r = axes + i;
        unsigned count;
        if (scanf("%u%u%u", &r->road_class, &r->lane_count, &count) != 3 ||
            count > CR_STOCK_KDK_MAX_POINTS) {
            goto fail;
        }
        r->axis.count = count;
        for (j = 0; j < count; ++j) {
            cr_stock_kdk_point_t *p = r->axis.points + j;
            if (scanf("%f%f%f", &p->x, &p->y, &p->z) != 3) {
                goto fail;
            }
        }
    }
    if (!cr_stock_kdk_prepare(doc, axes, roads, &input)) {
        goto fail;
    }
    if (!cr_stock_kdk_build(doc, &input, &mesh)) {
        goto fail;
    }
    printf("{\"prepared\":{\"central_class\":%u,\"central_contour\":[", input.central_class);
    for (i = 0; i < input.central_contour.count; ++i) {
        cr_stock_kdk_point_t p = input.central_contour.points[i];
        if (i) {
            putchar(',');
        }
        printf("[%.9g,%.9g,%.9g]", (double)p.x, (double)p.y, (double)p.z);
    }
    printf("],\"cuts\":[");
    for (i = 0; i < input.road_count; ++i) {
        if (i) {
            putchar(',');
        }
        putchar('[');
        for (j = 0; j < CR_STOCK_KDK_SIDE_COUNT; ++j) {
            if (j) {
                putchar(',');
            }
            printf("[%.9g,%.9g]", (double)input.roads[i].cut_start[j],
                   (double)input.roads[i].cut_end[j]);
        }
        putchar(']');
    }
    printf("],\"trimmed\":[");
    for (i = 0; i < input.road_count; ++i) {
        const cr_stock_kdk_approach_t *r = input.roads + i;
        float width, outer;
        cr_stock_kdk_path_t side;
        if (!cr_stock_kdk_width(doc, r->road_class, r->lane_count, &width, &outer)) {
            goto fail;
        }
        if (i) {
            putchar(',');
        }
        putchar('[');
        for (j = 0; j < CR_STOCK_KDK_SIDE_COUNT; ++j) {
            size_t k;
            float offset = (j < 2 ? width : outer) * .5f * (j % 2 ? 1 : -1);
            if (!cr_stock_kdk_offset(&r->axis, offset, &side) ||
                !cr_stock_kdk_trim(&side, r->cut_start[j], r->cut_end[j])) {
                goto fail;
            }
            if (j) {
                putchar(',');
            }
            putchar('[');
            for (k = 0; k < side.count; ++k) {
                cr_stock_kdk_point_t p = side.points[k];
                if (k) {
                    putchar(',');
                }
                printf("[%.9g,%.9g,%.9g]", (double)p.x, (double)p.y, (double)p.z);
            }
            putchar(']');
        }
        putchar(']');
    }
    printf("]},\"triangles\":[");
    for (i = 0; i < mesh.count; ++i) {
        cr_stock_kdk_triangle_t *t = mesh.triangles + i;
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
    printf("]}\n");
    cr_stock_kdk_free(doc);
    return 0;
fail:
    cr_stock_kdk_free(doc);
    return 1;
}
