/* Host data adapter: XML settings in, JSON result out. */
#include "research/stock_camera_scale_fit.h"
#include <stdio.h>
static float points[128][3];
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    cr_research_camera_fit_t result;
    unsigned width, height, count;
    int clamp;
    if (argc != 4 || scanf("%u %u %u %d", &width, &height, &count, &clamp) != 4 || count > 128 ||
        !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (scanf("%f %f %f", &points[i][0], &points[i][1], &points[i][2]) != 3) {
            cr_stock_kdk_free(doc);
            return 1;
        }
    }
    int ok = cr_research_camera_scale_fit(doc, argv[2], argv[3], width, height, points, count,
                                          clamp, &result);
    cr_stock_kdk_free(doc);
    if (!ok) {
        return 2;
    }
    printf("{\"accepted\":%d,\"scale\":%.9g,\"scales\":[", result.accepted, (double)result.scale);
    for (unsigned i = 0; i < result.count; ++i) {
        printf("%s%.9g", i ? "," : "", (double)result.scales[i]);
    }
    puts("]}");
    return 0;
}
