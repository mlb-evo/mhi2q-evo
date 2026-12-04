/* Host data adapter for comparison with the saved ARM opacity slices. */
#include "../../src/maneuver_render/stock_visibility.h"
#include <inttypes.h>
#include <stdio.h>
int main(void) {
    uint32_t start, now, duration;
    float initial;
    int appearing;
    while (scanf("%f %" SCNu32 " %" SCNu32 " %" SCNu32 " %d", &initial, &start, &now, &duration,
                 &appearing) == 5) {
        printf("%.9g\n", (double)cr_stock_blend_alpha(initial, now - start, duration, appearing));
    }
    return 0;
}
