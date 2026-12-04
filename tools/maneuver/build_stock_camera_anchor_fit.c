/* Complete XML/numeric fixture to JSON, no diagnostic stdout. */
#include "research/stock_camera_scale_fit.h"
#include <stdio.h>
static float points[128][3];
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    cr_research_camera_fit_t result;
    unsigned width, height, count;
    int clamp;
    float anchor[3], yaw;
    if (argc != 5 ||
        scanf("%u %u %u %d %f %f %f %f", &width, &height, &count, &clamp, &anchor[0], &anchor[1],
              &anchor[2], &yaw) != 8 ||
        count > 128 || !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (scanf("%f %f %f", &points[i][0], &points[i][1], &points[i][2]) != 3) {
            cr_stock_kdk_free(doc);
            return 1;
        }
    }
    int ok = cr_research_camera_anchor_fit(doc, argv[2], argv[3], argv[4], width, height, points,
                                           count, clamp, anchor, yaw, &result);
    cr_stock_kdk_free(doc);
    if (!ok) {
        return 2;
    }
    printf("{\"accepted\":%d,\"scale\":%.9g,\"eye\":[%.9g,%.9g,%.9g],\"target\":[%.9g,%.9g,%.9g],"
           "\"scales\":[",
           result.accepted, (double)result.scale, (double)result.pose.eye[0],
           (double)result.pose.eye[1], (double)result.pose.eye[2], (double)result.pose.target[0],
           (double)result.pose.target[1], (double)result.pose.target[2]);
    for (unsigned i = 0; i < result.count; ++i) {
        printf("%s%.9g", i ? "," : "", (double)result.scales[i]);
    }
    puts("]}");
    return 0;
}
