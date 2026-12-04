#include "../src/maneuver_render/stock_exit_axis.h"
#include "exit_axis_layout_native.h"
#include "../src/carplay_manager/navigation/view_selection.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    cr_stock_blob_t blob;
    cr_stock_kdk_t *doc;
    assert(cr_stock_resource_read(
        "local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview",
        "exitviewconfig_210x153.evx", &blob));
    assert(cr_stock_kdk_parse(blob.data, blob.size, &doc));
    float largest = 0;
    for (size_t i = 0; i < sizeof(native_axis_layouts) / sizeof(native_axis_layouts[0]); ++i) {
        float angle;
        if (native_axis_layouts[i].model_mode) {
            assert(cr_stock_exit_bifurcation_angle(doc, native_axis_layouts[i].direction, &angle));
        } else {
            assert(cr_stock_exit_direction_angle(doc, native_axis_layouts[i].direction, &angle));
        }
        cr_stock_exit_axis_t axis;
        switch (native_axis_layouts[i].kind) {
        case 0:
            assert(cr_stock_exit_axis_single(doc, angle, native_axis_layouts[i].parent, &axis));
            break;
        case 1:
            assert(
                cr_stock_exit_axis_bifurcation(doc, angle, native_axis_layouts[i].parent, &axis));
            break;
        case 2:
            assert(
                cr_stock_exit_axis_linked_entry(doc, angle, native_axis_layouts[i].parent, &axis));
            break;
        case 3:
            assert(
                cr_stock_exit_axis_linked_exit(doc, angle, native_axis_layouts[i].parent, &axis));
            break;
        default:
            assert(0);
        }
        assert(axis.count == native_axis_layouts[i].count);
        for (unsigned j = 0; j < axis.count; ++j) {
            assert(axis.segments[j].nominal_length == native_axis_layouts[i].lengths[j]);
            assert(axis.segments[j].depth == native_axis_layouts[i].depths[j]);
            assert(axis.segments[j].source_mark == native_axis_layouts[i].marks[j]);
            assert(axis.segments[j].stage_begin == native_axis_layouts[i].stages[j][0]);
            assert(axis.segments[j].stage_end == native_axis_layouts[i].stages[j][1]);
            for (unsigned k = 0; k < 4; ++k) {
                assert(axis.segments[j].curve.p[k].z == native_axis_layouts[i].points[j][k][2]);
                float dx =
                    fabsf(axis.segments[j].curve.p[k].x - native_axis_layouts[i].points[j][k][0]);
                float dy =
                    fabsf(axis.segments[j].curve.p[k].y - native_axis_layouts[i].points[j][k][1]);
                largest = fmaxf(largest, fmaxf(dx, dy));
                assert(dx < .0003f && dy < .0003f);
            }
            if (j) {
                assert(!memcmp(&axis.segments[j - 1].curve.p[3], &axis.segments[j].curve.p[0],
                               sizeof(cr_stock_kdk_point_t)));
            }
        }
        float frame[16];
        assert(cr_stock_exit_curve_end_frame(&axis.segments[axis.count - 1].curve, frame));
        for (unsigned k = 0; k < 16; ++k) {
            assert(fabsf(frame[k] - native_axis_layouts[i].end_frame[k]) < .0003f);
        }
        cr_stock_exit_axis_t saved = axis;
        assert(!cr_stock_exit_axis_linked_entry(doc, NAN, native_axis_layouts[i].parent, &axis));
        assert(!cr_stock_exit_axis_single(doc, 180, native_axis_layouts[i].parent, &axis));
        assert(!memcmp(&axis, &saved, sizeof(axis)));
    }
    for (size_t i = 0; i < sizeof(native_lane_spans) / sizeof(native_lane_spans[0]); ++i) {
        cp_exit_lane_span_t span;
        assert(cp_guidance_exit_lane_span(native_lane_spans[i].directions,
                                          native_lane_spans[i].count,
                                          native_lane_spans[i].direction, &span));
        assert(span.first == native_lane_spans[i].first);
        assert(span.last == native_lane_spans[i].last);
        assert(span.members == native_lane_spans[i].members);
        cp_exit_lane_span_t saved = span;
        unsigned invalid[] = {7, 16, 9};
        assert(!cp_guidance_exit_lane_span(invalid, 3, 7, &span));
        assert(!cp_guidance_exit_lane_span(NULL, 1, 7, &span));
        assert(!cp_guidance_exit_lane_span(NULL, 0, 16, &span));
        assert(!memcmp(&saved, &span, sizeof(span)));
    }
    {
        const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        cr_stock_exit_axis_t first, second;
        float first_angle, second_angle, parent[16];
        assert(cr_stock_exit_direction_angle(doc, 9, &first_angle));
        assert(cr_stock_exit_direction_angle(doc, 7, &second_angle));
        assert(cr_stock_exit_axis_linked_entry(doc, first_angle, identity, &first));
        assert(cr_stock_exit_curve_end_frame(&first.segments[2].curve, parent));
        assert(cr_stock_exit_axis_linked_exit(doc, second_angle, parent, &second));
        assert(!memcmp(&first.segments[2].curve.p[3], &second.segments[0].curve.p[0],
                       sizeof(cr_stock_kdk_point_t)));
        assert(fabsf(second.segments[1].curve.p[3].x - native_axis_layouts[54].points[1][3][0]) <
               .0003f);
        assert(fabsf(second.segments[1].curve.p[3].y - native_axis_layouts[54].points[1][3][1]) <
               .0003f);
    }
    float angle = 123;
    assert(!cr_stock_exit_direction_angle(doc, 16, &angle) && angle == 123);
    assert(!cr_stock_exit_bifurcation_angle(doc, 8, &angle) && angle == 123);
    assert(cr_stock_exit_direction_angle(doc, 7, &angle) && angle == 337.5f);
    assert(cr_stock_exit_bifurcation_angle(doc, 7, &angle) && angle == 350);
    assert(cr_stock_exit_bifurcation_angle(doc, 9, &angle) && angle == 10);
    /* Independent full native config -> producer -> clip vector, also used by
     * the straight compiler integration test. */
    assert(native_straight_shaft_tip[0] == 138.1883544921875f);
    assert(native_straight_shaft_tip[1] == 163.59536743164062f);
    cr_stock_kdk_free(doc);
    cr_stock_blob_free(&blob);
    printf("Exit axes: 55 native layouts and 28 manager lane spans passed; maximum coordinate "
           "delta %.9g\n",
           largest);
    return 0;
}
