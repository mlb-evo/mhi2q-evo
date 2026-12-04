#include "../src/maneuver_render/stock_camera_animation.h"
#include "../src/maneuver_render/stock_animation_time.h"
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <string.h>
static const char xml[] =
    "<ExitViewConfig><number name='AnimationTime' value='1500'/></ExitViewConfig>";
static float distance(const cr_stock_camera_pose_t *p) {
    float n = 0;
    unsigned i;
    for (i = 0; i < 3; ++i) {
        float d = p->eye[i] - p->target[i];
        n += d * d;
    }
    return sqrtf(n);
}
int main(void) {
    cr_stock_kdk_t *doc = NULL;
    cr_stock_camera_pose_t a = {{0, -430, 300}, {0, 0, 0}, 1}, b = {{430, 0, 300}, {0, 0, 0}, 1},
                           out;
    cr_stock_camera_animation_t animation;
    unsigned ms;
    assert(cr_stock_kdk_parse(xml, sizeof(xml) - 1, &doc));
    uint32_t duration;
    assert(cr_stock_animation_duration(doc, &duration) && duration == 1500);
    assert(cr_stock_animation_elapsed(UINT32_MAX - 15, 32) == 48);
    assert(cr_stock_animation_elapsed(1000, 999) == -1);
    assert(cr_stock_animation_fraction(750, duration) == .5f);
    assert(cr_stock_animation_fraction(-1, duration) < 0);
    assert(cr_stock_animation_fraction(0, 0) == 1);
    assert(cr_stock_camera_animation_begin(doc, &a, &b, 10000, &animation));
    for (ms = 0; ms <= 1600; ms += 25) {
        assert(cr_stock_camera_animation_sample(&animation, 10000 + ms, &out));
        assert(fabsf(distance(&out) - distance(&a)) < .0002f);
        assert(animation.active == (ms < 1500));
    }
    assert(cr_stock_camera_interpolate(&a, &b, 750, 1500, &out));
    /* Independent saved-ARM midpoint includes radius correction above z=300. */
    assert(fabsf(out.eye[2] - 368.244873f) < .0002f);
    assert(cr_stock_camera_interpolate(&a, &b, -1, 1500, &out) && out.eye[0] < 0);
    assert(cr_stock_camera_interpolate(&a, &b, 0, 0, &out));
    assert(fabsf(out.eye[0] - 430) < .0001f);
    assert(cr_stock_camera_animation_begin(doc, &a, &b, UINT32_MAX - 15, &animation));
    assert(cr_stock_camera_animation_sample(&animation, 32, &out));
    cr_stock_camera_pose_t expected;
    assert(cr_stock_camera_interpolate(&a, &b, 48, 1500, &expected));
    assert(!memcmp(&out, &expected, sizeof(out)) && animation.active);
    b.eye[0] = NAN;
    assert(!cr_stock_camera_interpolate(&a, &b, 0, 1500, &out));
    b.eye[0] = 430;
    assert(!cr_stock_camera_interpolate(&a, &b, 0, UINT32_MAX, &out));
    assert(!cr_stock_camera_interpolate(&a, &b, 0, 1500, NULL));
    assert(!cr_stock_camera_animation_begin(NULL, &a, &b, 0, &animation));
    assert(!cr_stock_camera_animation_sample(&animation, 0, &out));
    doc->entries[0].numbers[0] = 777;
    assert(cr_stock_animation_duration(doc, &duration) && duration == 777);
    doc->entries[0].numbers[0] = -1;
    assert(!cr_stock_camera_animation_begin(doc, &a, &b, 0, &animation));
    doc->entries[0].numbers[0] = 0;
    assert(cr_stock_camera_animation_begin(doc, &a, &b, 0, &animation));
    assert(cr_stock_camera_animation_sample(&animation, 0, &out) && !animation.active);
    cr_stock_kdk_free(doc);
    return 0;
}
