#include "stock_runtime_math.h"
#include <math.h>
#include <string.h>
int cr_stock_runtime_matrices(const float clip[16], const float view[16], float scale,
                              float out[16], float mv[16], float n[16]) {
    static const unsigned columns[] = {0, 2, 1};
    float a[3][3], cof[3][3], det;
    unsigned r, c;
    if (!clip || !view || !out || !mv || !n || !isfinite(scale) || scale <= 0) {
        return 0;
    }
    if (view[3] != 0 || view[7] != 0 || view[11] != 0 || view[15] != 1) {
        return 0;
    }
    for (c = 0; c < 4; ++c) {
        for (r = 0; r < 4; ++r) {
            if (!isfinite(clip[c * 4 + r]) || !isfinite(view[c * 4 + r])) {
                return 0;
            }
            out[c * 4 + r] = clip[(c < 3 ? columns[c] : c) * 4 + r] * (c == 3 ? scale : 1);
            mv[c * 4 + r] = view[(c < 3 ? columns[c] : c) * 4 + r] * (c == 3 && r < 3 ? scale : 1);
            if (!isfinite(out[c * 4 + r]) || !isfinite(mv[c * 4 + r])) {
                return 0;
            }
        }
    }
    for (r = 0; r < 3; ++r) {
        for (c = 0; c < 3; ++c) {
            a[r][c] = mv[4 * c + r];
        }
    }
    for (r = 0; r < 3; ++r) {
        for (c = 0; c < 3; ++c) {
            cof[r][c] = a[(r + 1) % 3][(c + 1) % 3] * a[(r + 2) % 3][(c + 2) % 3] -
                        a[(r + 1) % 3][(c + 2) % 3] * a[(r + 2) % 3][(c + 1) % 3];
        }
    }
    det = a[0][0] * cof[0][0] + a[0][1] * cof[0][1] + a[0][2] * cof[0][2];
    if (!isfinite(det) || fabsf(det) < 1e-8f) {
        return 0;
    }
    memset(n, 0, 16 * sizeof(float));
    n[15] = 1;
    for (c = 0; c < 3; ++c) {
        for (r = 0; r < 3; ++r) {
            n[c * 4 + r] = cof[r][c] / det;
        }
        n[c * 4 + 3] = -(mv[12] * n[c * 4] + mv[13] * n[c * 4 + 1] + mv[14] * n[c * 4 + 2]);
    }
    for (c = 0; c < 16; ++c) {
        if (!isfinite(n[c])) {
            return 0;
        }
    }
    return 1;
}
