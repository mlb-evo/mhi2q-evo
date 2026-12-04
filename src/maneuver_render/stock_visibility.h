#ifndef CR_STOCK_VISIBILITY_H
#define CR_STOCK_VISIBILITY_H
#include <stdint.h>

/* P5092 GuidanceViewBlender arithmetic, 0xa5ce04/0xa5ce90. Elapsed time is
 * wrapping uint32 milliseconds. Duration measures a full 0->1 alpha change;
 * reversing at partial alpha retains that slope, not a fresh full duration.
 * Callers supply finite initial alpha in [0,1]. This evaluates opacity only,
 * not native mode masks, callbacks, renderer ownership or stop scheduling. */
static inline float cr_stock_blend_alpha(float initial, uint32_t elapsed_ms, uint32_t duration_ms,
                                         int appearing) {
    float alpha;
    if (!duration_ms) {
        return appearing ? 1.0f : 0.0f;
    }
    alpha = (float)elapsed_ms / (float)duration_ms;
    alpha = appearing ? initial + alpha : initial - alpha;
    return appearing ? (alpha >= 1.0f ? 1.0f : alpha) : (alpha <= 0.0f ? 0.0f : alpha);
}

typedef struct {
    uint32_t started_ms, duration_ms;
    float alpha;
    int active;
} cr_stock_reveal_t;
static inline void cr_stock_reveal_begin(cr_stock_reveal_t *state, uint32_t now_ms,
                                         uint32_t duration_ms) {
    state->started_ms = now_ms;
    state->duration_ms = duration_ms;
    state->alpha = cr_stock_blend_alpha(0, 0, duration_ms, 1);
    state->active = state->alpha < 1;
}
static inline int cr_stock_reveal_tick(cr_stock_reveal_t *state, uint32_t now_ms) {
    if (!state->active) {
        return 0;
    }
    state->alpha = cr_stock_blend_alpha(0, now_ms - state->started_ms, state->duration_ms, 1);
    state->active = state->alpha < 1;
    return 1;
}
/* CLEAR withdraws ownership immediately; never keep drawing until a fade ends. */
static inline void cr_stock_reveal_clear(cr_stock_reveal_t *state) {
    state->alpha = 0;
    state->active = 0;
}
#endif
