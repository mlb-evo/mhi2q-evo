/* XML and numeric fixture adapter; stdout is JSON data. */
#include "research/stock_camera_anchor.h"
#include <stdio.h>
static void array(const char *name, const float *values, unsigned count) {
    printf("\"%s\":[", name);
    for (unsigned i = 0; i < count; ++i) {
        printf("%s%.9g", i ? "," : "", (double)values[i]);
    }
    putchar(']');
}
int main(int argc, char **argv) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_camera_pose_t pose;
    cr_stock_kdk_camera_t camera;
    const float up[] = {0, 0, 1};
    unsigned width, height;
    float anchor[3], yaw;
    if (argc != 3 ||
        scanf("%u %u %f %f %f %f", &width, &height, &anchor[0], &anchor[1], &anchor[2], &yaw) !=
            6 ||
        !cr_stock_kdk_load(argv[1], &doc)) {
        return 1;
    }
    const cr_stock_kdk_entry_t *initial = cr_stock_kdk_find(doc, "CameraScale");
    if (!initial || initial->count != 1) {
        cr_stock_kdk_free(doc);
        return 2;
    }
    int ok = cr_research_camera_anchor(doc, argv[2], width, height, anchor, yaw,
                                       initial->numbers[0], &pose) &&
             cr_stock_kdk_camera_build_pose(doc, &pose, up, width, height, &camera);
    cr_stock_kdk_free(doc);
    if (!ok) {
        return 2;
    }
    putchar('{');
    array("eye", pose.eye, 3);
    putchar(',');
    array("target", pose.target, 3);
    printf(",\"scale\":%.9g,", (double)pose.scale);
    array("view", camera.view, 16);
    putchar(',');
    array("projection", camera.projection, 16);
    puts("}");
    return 0;
}
