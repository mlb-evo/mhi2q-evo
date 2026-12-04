/* Host adapter: numeric stdin fixtures, JSON stdout data. */
#include "../../src/maneuver_render/stock_camera_animation.h"
#include <stdio.h>
int main(void) {
    cr_stock_camera_pose_t from, to, result;
    cr_stock_camera_animation_t animation;
    cr_stock_kdk_t *doc = NULL;
    uint32_t start, now, duration;
    unsigned i;
    char xml[128];
    if (scanf("%u%u%u", &start, &now, &duration) != 3) {
        return 1;
    }
    for (i = 0; i < 7; ++i) {
        if (scanf("%f", i < 3 ? from.eye + i : i < 6 ? from.target + i - 3 : &from.scale) != 1) {
            return 1;
        }
    }
    for (i = 0; i < 7; ++i) {
        if (scanf("%f", i < 3 ? to.eye + i : i < 6 ? to.target + i - 3 : &to.scale) != 1) {
            return 1;
        }
    }
    int bytes = snprintf(
        xml, sizeof(xml),
        "<ExitViewConfig><number name='AnimationTime' value='%u'/></ExitViewConfig>", duration);
    if (bytes < 0 || (size_t)bytes >= sizeof(xml) ||
        !cr_stock_kdk_parse(xml, (size_t)bytes, &doc)) {
        return 1;
    }
    int ok = cr_stock_camera_animation_begin(doc, &from, &to, start, &animation) &&
             cr_stock_camera_animation_sample(&animation, now, &result);
    cr_stock_kdk_free(doc);
    if (!ok) {
        return 2;
    }
    printf("{\"eye\":[%.9g,%.9g,%.9g],\"target\":[%.9g,%.9g,%.9g],\"scale\":%.9g,\"active\":%s}\n",
           (double)result.eye[0], (double)result.eye[1], (double)result.eye[2],
           (double)result.target[0], (double)result.target[1], (double)result.target[2],
           (double)result.scale, animation.active ? "true" : "false");
    return 0;
}
