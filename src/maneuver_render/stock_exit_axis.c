#include "stock_exit_axis.h"
#include <math.h>
#include <string.h>
static int size(const cr_stock_kdk_t *doc, const char *name, float *out) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!e || e->type != CR_STOCK_SIZE || e->count != 1 || !isfinite(e->numbers[0]) ||
        e->numbers[0] <= 0) {
        return 0;
    }
    *out = e->numbers[0];
    return 1;
}
static int angle(const cr_stock_kdk_t *doc, const char *name, unsigned count, unsigned index,
                 float *out) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!out || !e || e->type != CR_STOCK_SIZE_ARRAY || e->count != count || index >= count ||
        !isfinite(e->numbers[index]) || e->numbers[index] < 0 || e->numbers[index] >= 360) {
        return 0;
    }
    float value = e->numbers[index] - 180;
    if (value < 0) {
        value += 360;
    }
    *out = value;
    return 1;
}
int cr_stock_exit_direction_angle(const cr_stock_kdk_t *doc, unsigned direction, float *out) {
    return angle(doc, "AnglesExit", CR_EXIT_DIRECTION_COUNT, direction, out);
}
int cr_stock_exit_bifurcation_angle(const cr_stock_kdk_t *doc, unsigned direction, float *out) {
    if (direction != CP_EXIT_DIRECTION_BIFURCATION_LEFT &&
        direction != CP_EXIT_DIRECTION_BIFURCATION_RIGHT) {
        return 0;
    }
    return angle(doc, "AnglesBifurcation", CR_EXIT_BIFURCATION_COUNT,
                 direction == CP_EXIT_DIRECTION_BIFURCATION_LEFT ? 0 : 1, out);
}
static int first_lengths(const cr_stock_kdk_t *doc, float lengths[3], float *total) {
    if (!size(doc, "Bend1Length", &lengths[0]) || !size(doc, "Shoulder2Length", &lengths[1]) ||
        !size(doc, "Ramp2Length", &lengths[2])) {
        return 0;
    }
    *total = lengths[0] + lengths[1] + lengths[2];
    return isfinite(*total) && *total > 0;
}
static int pair(float first, float last, float bend, const float parent[16],
                cr_stock_exit_axis_t *out) {
    cr_stock_exit_axis_t result = {0};
    float frame[16];
    cr_stock_exit_axis_segment_t *a = &result.segments[0], *b = &result.segments[1];
    if (!out || !cr_stock_exit_curve_build(0, first, bend, 0, parent, &a->curve) ||
        !cr_stock_exit_curve_end_frame(&a->curve, frame) ||
        !cr_stock_exit_curve_build(0, last, 0, 0, frame, &b->curve)) {
        return 0;
    }
    a->nominal_length = first;
    b->nominal_length = last;
    a->depth = bend != 0 ? CR_EXIT_CURVE_BEND_DEPTH : CR_EXIT_CURVE_STRAIGHT_DEPTH;
    b->depth = CR_EXIT_CURVE_STRAIGHT_DEPTH;
    a->stage_begin = b->stage_begin = 3;
    a->stage_end = b->stage_end = 4;
    result.count = 2;
    *out = result;
    return 1;
}
int cr_stock_exit_axis_single(const cr_stock_kdk_t *doc, float bend, const float parent[16],
                              cr_stock_exit_axis_t *out) {
    float lengths[3], total, last;
    return first_lengths(doc, lengths, &total) && size(doc, "ExitLength", &last) &&
           pair(total, last, bend, parent, out);
}
int cr_stock_exit_axis_bifurcation(const cr_stock_kdk_t *doc, float bend, const float parent[16],
                                   cr_stock_exit_axis_t *out) {
    cr_stock_exit_axis_t result = {0};
    float lengths[3], total, last;
    if (!out || !first_lengths(doc, lengths, &total) || !size(doc, "ExitLength", &last) ||
        !cr_stock_exit_curve_build(0, total + last, bend, 0, parent, &result.segments[0].curve)) {
        return 0;
    }
    result.segments[0].nominal_length = total + last;
    result.segments[0].depth = bend != 0 ? CR_EXIT_CURVE_BEND_DEPTH : CR_EXIT_CURVE_STRAIGHT_DEPTH;
    result.segments[0].stage_begin = 3;
    result.segments[0].stage_end = 4;
    result.count = 1;
    *out = result;
    return 1;
}
int cr_stock_exit_axis_linked_entry(const cr_stock_kdk_t *doc, float bend, const float parent[16],
                                    cr_stock_exit_axis_t *out) {
    cr_stock_exit_axis_t result = {0};
    cr_stock_exit_curve_t whole, remainder;
    float lengths[3], total;
    if (!out || !first_lengths(doc, lengths, &total) ||
        !cr_stock_exit_curve_build(0, total, bend, 0, parent, &whole) ||
        !cr_stock_exit_curve_split(&whole, lengths[0] / total, &result.segments[0].curve,
                                   &remainder) ||
        !cr_stock_exit_curve_split(&remainder, lengths[1] / (total - lengths[0]),
                                   &result.segments[1].curve, &result.segments[2].curve)) {
        return 0;
    }
    for (unsigned i = 0; i < CR_EXIT_AXIS_SEGMENTS; ++i) {
        result.segments[i].nominal_length = lengths[i];
        result.segments[i].depth = CR_EXIT_CURVE_BEND_DEPTH;
        result.segments[i].stage_begin = i;
        result.segments[i].stage_end = i + 1;
    }
    result.segments[1].source_mark = 1; /* Raw native +3C metadata, not a lane role. */
    result.count = CR_EXIT_AXIS_SEGMENTS;
    *out = result;
    return 1;
}
int cr_stock_exit_axis_linked_exit(const cr_stock_kdk_t *doc, float bend, const float parent[16],
                                   cr_stock_exit_axis_t *out) {
    float first, last;
    return size(doc, "Bend2Length", &first) && size(doc, "ExitLength", &last) &&
           pair(first, last, bend, parent, out);
}
int cr_stock_exit_axis_parallel_entry(const cr_stock_kdk_t *doc, int side, const float parent[16],
                                      cr_stock_exit_axis_t *out) {
    /* Original binary32 arm fractions of the straight constructor. */
    const float factor = 0.390524297952652f, other = 0.6094757318496704f;
    static const char *const names[CR_EXIT_AXIS_SEGMENTS] = {
        "Bend1LengthParallelRoad", "Shoulder2LengthParallelRoad", "Ramp2LengthParallelRoad"};
    cr_stock_exit_axis_t result = {0};
    cr_stock_exit_curve_t whole;
    float lengths[CR_EXIT_AXIS_SEGMENTS], distance, frame[16];
    if (!out || !parent || !side) {
        return 0;
    }
    for (unsigned i = 0; i < CR_EXIT_AXIS_SEGMENTS; ++i) {
        if (!size(doc, names[i], &lengths[i])) {
            return 0;
        }
    }
    if (!size(doc, "ParallelRoadDistance", &distance)) {
        return 0;
    }
    float total = lengths[0] + lengths[1], x = side < 0 ? -distance : distance;
    const float local[4][2] = {{0, 0}, {0, factor * total}, {x, other * total}, {x, total}};
    for (unsigned i = 0; i < 4; ++i) {
        whole.p[i] = (cr_stock_kdk_point_t){
            parent[0] * local[i][0] + parent[1] * local[i][1] + parent[3],
            parent[4] * local[i][0] + parent[5] * local[i][1] + parent[7], 0};
    }
    if (!cr_stock_exit_curve_split(&whole, lengths[0] / total, &result.segments[0].curve,
                                   &result.segments[1].curve) ||
        !cr_stock_exit_curve_end_frame(&result.segments[1].curve, frame) ||
        !cr_stock_exit_curve_build(0, lengths[2], 0, 0, frame, &result.segments[2].curve)) {
        return 0;
    }
    for (unsigned i = 0; i < CR_EXIT_AXIS_SEGMENTS; ++i) {
        result.segments[i].nominal_length = lengths[i];
        result.segments[i].depth = CR_EXIT_CURVE_BEND_DEPTH;
        result.segments[i].stage_begin = i;
        result.segments[i].stage_end = i + 1;
    }
    result.segments[1].source_mark = 1; /* Raw native +3C metadata, not a lane role. */
    result.count = CR_EXIT_AXIS_SEGMENTS;
    *out = result;
    return 1;
}
