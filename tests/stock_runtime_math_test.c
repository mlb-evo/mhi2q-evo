#include "../src/maneuver_render/stock_runtime_math.h"
#include <assert.h>
#include <math.h>
static void point(const float *m, const float *p, float out[4]) {
    unsigned r, c;
    for (r = 0; r < 4; ++r) {
        out[r] = 0;
        for (c = 0; c < 4; ++c) {
            out[r] += m[c * 4 + r] * p[c];
        }
    }
}
int main(void) {
    float clip[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    float view[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1};
    const float p[] = {3, 4, 5, 1}, native[] = {6, 10, 8, 1};
    float m[16], v[16], n[16], a[4], b[4];
    unsigned r, c, k;
    assert(cr_stock_runtime_matrices(clip, view, 2, m, v, n));
    point(clip, p, a);
    point(m, native, b);
    for (r = 0; r < 4; ++r) {
        assert(b[r] == 2 * a[r]);
    }
    point(view, p, a);
    point(v, native, b);
    for (r = 0; r < 3; ++r) {
        assert(b[r] == 2 * a[r]);
    }
    assert(b[3] == 1);
    for (r = 0; r < 4; ++r) {
        for (c = 0; c < 4; ++c) {
            float product = 0;
            for (k = 0; k < 4; ++k) {
                product += n[r * 4 + k] * v[c * 4 + k];
            }
            assert(fabsf(product - (r == c)) < 1e-6f);
        }
    }
    /* Interpolated view remains invertible; dot products and projected XY do
     * not depend on old/new unit systems at intermediate transition times. */
    for (k = 0; k <= 4; ++k) {
        float t = k / 4.0f;
        view[0] = 1 - t;
        view[1] = t;
        view[4] = -t;
        view[5] = 1 - t;
        assert(cr_stock_runtime_matrices(clip, view, 2, m, v, n));
        for (r = 0; r < 3; ++r) {
            for (c = 0; c < 3; ++c) {
                float product =
                    n[r * 4] * v[c * 4] + n[r * 4 + 1] * v[c * 4 + 1] + n[r * 4 + 2] * v[c * 4 + 2];
                assert(fabsf(product - (r == c)) < 1e-6f);
            }
        }
    }
    view[15] = 0;
    assert(!cr_stock_runtime_matrices(clip, view, 2, m, v, n));
    view[15] = 1;
    clip[0] = NAN;
    assert(!cr_stock_runtime_matrices(clip, view, 2, m, v, n));
    clip[0] = 1;
    assert(!cr_stock_runtime_matrices(clip, view, 0, m, v, n));
    return 0;
}
