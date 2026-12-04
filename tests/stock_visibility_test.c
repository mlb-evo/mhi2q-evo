#include "../src/maneuver_render/stock_visibility.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
static void close_alpha(float actual, float expected) {
    assert(fabsf(actual - expected) < 1e-6f);
}
int main(void) {
    cr_stock_reveal_t state = {0};
    cr_stock_reveal_begin(&state, 1000, 300);
    assert(state.alpha == 0 && state.active);
    assert(cr_stock_reveal_tick(&state, 1000));
    close_alpha(state.alpha, 0);
    assert(cr_stock_reveal_tick(&state, 1150));
    close_alpha(state.alpha, .5f);
    /* A dropped frame jumps to elapsed time, with no accumulated frame error. */
    assert(cr_stock_reveal_tick(&state, 1600));
    assert(state.alpha == 1 && !state.active);
    assert(!cr_stock_reveal_tick(&state, 1700));
    for (unsigned step = 20; step <= 50; step += 10) {
        cr_stock_reveal_begin(&state, 0xfffffff0u, 300);
        for (unsigned t = 0; t < 300; t += step) {
            cr_stock_reveal_tick(&state, 0xfffffff0u + t);
            close_alpha(state.alpha, (float)t / 300);
        }
        cr_stock_reveal_tick(&state, 0xfffffff0u + 300);
        assert(state.alpha == 1 && !state.active);
    }
    cr_stock_reveal_begin(&state, 50, 0);
    assert(state.alpha == 1 && !state.active);
    cr_stock_reveal_begin(&state, 50, 300);
    cr_stock_reveal_tick(&state, 200);
    cr_stock_reveal_clear(&state);
    assert(!cr_stock_reveal_tick(&state, 400) && state.alpha == 0);
    cr_stock_reveal_begin(&state, 500, 300);
    assert(state.alpha == 0 && state.active);
    close_alpha(cr_stock_blend_alpha(.4f, 180, 300, 1), 1);
    close_alpha(cr_stock_blend_alpha(.4f, 120, 300, 0), 0);
    puts("Stock visibility: elapsed-time reveal, dropped frames, wrap, reversal and CLEAR pass");
    return 0;
}
