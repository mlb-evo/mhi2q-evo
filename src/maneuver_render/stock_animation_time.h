#ifndef CR_STOCK_ANIMATION_TIME_H
#define CR_STOCK_ANIMATION_TIME_H
#include "stock_resources.h"
#include <limits.h>
#include <math.h>

/* Native temporal-camera clock. Reusing it for schematic arrow handoffs is
 * project synchronization, not a recovered stock arrow-motion algorithm. */
static inline int cr_stock_animation_duration(const cr_stock_kdk_t *doc, uint32_t *out_ms) {
    const cr_stock_kdk_entry_t *time = cr_stock_kdk_find(doc, "AnimationTime");
    if (!out_ms || !time || time->type != CR_STOCK_NUMBER || time->count != 1 ||
        !isfinite(time->numbers[0]) || time->numbers[0] < 0 ||
        (double)time->numbers[0] > INT32_MAX || floorf(time->numbers[0]) != time->numbers[0]) {
        return 0;
    }
    *out_ms = (uint32_t)time->numbers[0];
    return 1;
}
static inline int32_t cr_stock_animation_elapsed(uint32_t started_ms, uint32_t now_ms) {
    uint32_t raw = now_ms - started_ms;
    return (int32_t)(raw <= INT32_MAX ? (int64_t)raw : (int64_t)raw - INT64_C(4294967296));
}
/* Native has an upper clamp only; callers validate duration <= INT32_MAX. */
static inline float cr_stock_animation_fraction(int32_t elapsed_ms, uint32_t duration_ms) {
    float t = duration_ms ? (float)elapsed_ms / (float)duration_ms : 1;
    return elapsed_ms >= (int32_t)duration_ms || t >= 1 ? 1 : t;
}
#endif
