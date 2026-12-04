#ifndef TEST_KDK_ARROW_PATHS_H
#define TEST_KDK_ARROW_PATHS_H
#include "kdk_arrow.h"
#include <math.h>
#include <string.h>

static void fixture_point(route_path_t *p, float x, float z) {
    int i = p->pt_count++;
    p->px[i] = x;
    p->py[i] = z;
    p->dist[i] = i ? p->dist[i - 1] + hypotf(x - p->px[i - 1], z - p->py[i - 1]) : 0;
    p->total_length = p->dist[i];
}

/* Straight, right 90, left 90, right 135 and right 180 degrees. */
static void fixture_path(route_path_t *p, int fixture) {
    const float pi = 3.14159265358979323846f;
    memset(p, 0, sizeof(*p));
    fixture_point(p, 0, -0.75f);
    if (!fixture) {
        fixture_point(p, 0, 0.45f);
        return;
    }
    fixture_point(p, 0, -0.25f);
    float turn = fixture <= 2 ? pi / 2 : fixture == 3 ? pi * 0.75f : pi;
    float mirror = fixture == 2 ? -1 : 1;
    int i;
    for (i = 1; i <= 30; ++i) {
        float a = turn * i / 30;
        fixture_point(p, mirror * 0.3f * (1 - cosf(a)), -0.25f + 0.3f * sinf(a));
    }
    fixture_point(p, p->px[p->pt_count - 1] + mirror * 0.22f * sinf(turn),
                  p->py[p->pt_count - 1] + 0.22f * cosf(turn));
}
#endif
