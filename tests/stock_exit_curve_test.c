#include "../src/maneuver_render/stock_exit_curve.h"
#include "../src/maneuver_render/stock_kdk_geometry.h"
#include "../src/maneuver_render/stock_kdk_arrow.h"
#include "exit_curve_native.h"
#include "exit_curve_clip_native.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
static void close_point(cr_stock_kdk_point_t p, const float expected[3]) {
    assert(fabsf(p.x - expected[0]) < .0003f);
    assert(fabsf(p.y - expected[1]) < .0003f);
    assert(p.z == expected[2]);
}
/* Independent double-precision Bernstein evaluation. */
static cr_stock_kdk_point_t evaluate(const cr_stock_exit_curve_t *c, double t) {
    double s = 1 - t, weights[4] = {s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t};
    double x = 0, y = 0;
    for (unsigned i = 0; i < 4; ++i) {
        x += weights[i] * c->p[i].x;
        y += weights[i] * c->p[i].y;
    }
    return (cr_stock_kdk_point_t){(float)x, (float)y, 0};
}
static float segment_distance(cr_stock_kdk_point_t p, cr_stock_kdk_point_t a,
                              cr_stock_kdk_point_t b) {
    double x = b.x - a.x, y = b.y - a.y;
    double t = ((p.x - a.x) * x + (p.y - a.y) * y) / (x * x + y * y);
    t = fmax(0, fmin(1, t));
    return (float)hypot(p.x - a.x - t * x, p.y - a.y - t * y);
}
static void tessellation(const cr_stock_exit_curve_t *c) {
    cr_stock_kdk_path_t path;
    assert(cr_stock_exit_curve_sample(c, .1f, &path));
    assert(!memcmp(&path.points[0], &c->p[0], sizeof(c->p[0])));
    assert(!memcmp(&path.points[path.count - 1], &c->p[3], sizeof(c->p[3])));
    for (unsigned i = 0; i <= 1000; ++i) {
        cr_stock_kdk_point_t p = evaluate(c, i / 1000.0);
        float closest = INFINITY;
        for (size_t j = 1; j < path.count; ++j) {
            closest = fminf(closest, segment_distance(p, path.points[j - 1], path.points[j]));
        }
        assert(closest <= .1001f);
    }
    cr_stock_exit_curve_t l, r;
    for (unsigned i = 0; i <= 10; ++i) {
        float t = i / 10.f;
        assert(cr_stock_exit_curve_split(c, t, &l, &r));
        for (unsigned j = 0; j <= 10; ++j) {
            float u = j / 10.f;
            cr_stock_kdk_point_t p = evaluate(c, t * u), a = evaluate(&l, u);
            assert(hypotf(p.x - a.x, p.y - a.y) < .0001f);
            p = evaluate(c, t + (1 - t) * u);
            a = evaluate(&r, u);
            assert(hypotf(p.x - a.x, p.y - a.y) < .0001f);
        }
        assert(!memcmp(&l.p[3], &r.p[0], sizeof(l.p[3])));
    }
}
int main(void) {
    for (size_t i = 0; i < sizeof(native_curves) / sizeof(native_curves[0]); ++i) {
        cr_stock_exit_curve_t c;
        float frame[16];
        assert(cr_stock_exit_curve_build(native_curves[i].start, native_curves[i].length,
                                         native_curves[i].angle, native_curves[i].pivot_x,
                                         native_curves[i].frame, &c));
        for (unsigned p = 0; p < 4; ++p) {
            close_point(c.p[p], native_curves[i].points[p]);
        }
        assert(cr_stock_exit_curve_end_frame(&c, frame));
        for (unsigned p = 0; p < 16; ++p) {
            assert(fabsf(frame[p] - native_curves[i].end_frame[p]) < .0003f);
        }
        tessellation(&c);
    }
    for (size_t i = 0; i < sizeof(native_curve_clips) / sizeof(native_curve_clips[0]); ++i) {
        cr_stock_exit_curve_t c;
        for (unsigned j = 0; j < 4; ++j) {
            c.p[j] = (cr_stock_kdk_point_t){native_curve_clips[i].source[j][0],
                                            native_curve_clips[i].source[j][1], 0};
        }
        cr_stock_kdk_path_t sampled;
        assert(cr_stock_exit_curve_native_sample(&c, native_curve_clips[i].depth, &sampled));
        assert(sampled.count == native_curve_clips[i].sample_count);
        for (size_t j = 0; j < sampled.count; ++j) {
            close_point(sampled.points[j], native_curve_clips[i].samples[j]);
        }
        float length;
        assert(cr_stock_exit_curve_native_length(&c, native_curve_clips[i].depth, &length));
        assert(fabsf(length - native_curve_clips[i].length) < .0001f);
        cr_stock_exit_curve_arrow_t cut;
        assert(cr_stock_exit_curve_arrow_cut(
            &c, native_curve_clips[i].depth, native_curve_clips[i].nominal_length,
            native_curve_clips[i].cut, native_curve_clips[i].head_length, &cut));
        for (unsigned j = 0; j < 4; ++j) {
            close_point(cut.shaft.p[j], native_curve_clips[i].shaft[j]);
            close_point(cut.head.p[j], native_curve_clips[i].head[j]);
        }
        assert(
            cr_stock_exit_curve_native_sample(&cut.shaft, native_curve_clips[i].depth, &sampled));
        static cr_stock_kdk_arrow_t mesh;
        assert(cr_stock_arrow_from_parameters(&sampled, &cut.head.p[3], 6.5f, 14, 3, .3f, 0x61b2f0,
                                              &mesh));
        cr_stock_exit_curve_arrow_t saved = cut;
        assert(!cr_stock_exit_curve_arrow_cut(&c, 1, 120, 20, 25, &cut));
        assert(!cr_stock_exit_curve_arrow_cut(&c, 3, 120, 120, 25, &cut));
        assert(!cr_stock_exit_curve_arrow_cut(&c, 3, 120, 0, 25, &cut));
        assert(!cr_stock_exit_curve_arrow_cut(&c, 3, 120, 20, NAN, &cut));
        assert(!memcmp(&cut, &saved, sizeof(cut)));
    }
    /* Dense left/right coverage, including near-straight and near-returning axes. */
    for (int a = -179; a <= 179; ++a) {
        cr_stock_exit_curve_t left, right;
        assert(cr_stock_exit_curve_build(0, 120, (float)a, 0, identity, &right));
        assert(cr_stock_exit_curve_build(0, 120, (float)-a, 0, identity, &left));
        for (unsigned i = 0; i < 4; ++i) {
            assert(fabsf(left.p[i].x + right.p[i].x) < .0001f);
            assert(fabsf(left.p[i].y - right.p[i].y) < .0001f);
        }
        tessellation(&right);
    }
    /* A resolved fork can share an entry frame; neither branch changes the
     * other. This supplies geometry only, not inferred lane connections. */
    cr_stock_exit_curve_t entry, branches[3];
    float frame[16];
    assert(cr_stock_exit_curve_build(0, 60, 0, 0, identity, &entry));
    assert(cr_stock_exit_curve_end_frame(&entry, frame));
    for (int i = 0; i < 3; ++i) {
        assert(cr_stock_exit_curve_build(0, 120, (i - 1) * 30.f, 0, frame, &branches[i]));
        assert(!memcmp(&branches[i].p[0], &entry.p[3], sizeof(entry.p[3])));
        cr_stock_kdk_path_t axis, offset;
        assert(cr_stock_exit_curve_sample(&branches[i], .1f, &axis));
        assert(cr_stock_kdk_offset(&axis, 3.25f, &offset));
        static cr_stock_kdk_mesh_t strip;
        assert(cr_stock_kdk_strip(&axis, &offset, 0x222222, &strip));
        assert(strip.count > 0);
        /* Existing native3D arrow profile consumes curved sampled axes. */
        float end[16];
        assert(cr_stock_exit_curve_end_frame(&branches[i], end));
        cr_stock_kdk_point_t tip = {end[3] + 25 * end[1], end[7] + 25 * end[5], 0};
        static cr_stock_kdk_arrow_t arrow;
        assert(cr_stock_arrow_from_parameters(&axis, &tip, 6.5f, 14, 3, .3f, 0x61b2f0, &arrow));
        assert(arrow.vertex_count > 0);
    }
    /* Chained native frame vectors, not independently supplied host parents. */
    for (unsigned group = 0; group < 4; ++group) {
        cr_stock_exit_segment_t segments[3];
        for (unsigned j = 0; j < 3; ++j) {
            size_t k = 14 + 3 * group + j;
            segments[j] =
                (cr_stock_exit_segment_t){native_curves[k].length, native_curves[k].angle, 0};
        }
        cr_stock_kdk_path_t path;
        assert(cr_stock_exit_curve_chain(segments, 3, identity, .1f, &path));
        size_t next = 0;
        for (unsigned j = 0; j < 3; ++j) {
            const float *end = native_curves[14 + 3 * group + j].points[3];
            while (next < path.count &&
                   hypotf(path.points[next].x - end[0], path.points[next].y - end[1]) > .0003f) {
                ++next;
            }
            assert(next < path.count);
            ++next;
        }
        assert(next == path.count);
    }
    /* Local geometry templates exercise a left/right offshoot, a parallel
     * merge/exit transition and a linked pair. These are resolved geometric
     * inputs, not a reconstruction of OEM mode/connection selection. */
    const cr_stock_exit_segment_t templates[][4] = {
        {{60, 0, 0}, {55, 30, 0}, {140, 0, 0}, {10, 0, 0}},
        {{60, 0, 0}, {55, -30, 0}, {140, 0, 0}, {10, 0, 0}},
        {{60, 0, 0}, {55, 30, 0}, {55, -30, 0}, {140, 0, 0}},
        {{60, 0, 0}, {55, -30, 0}, {55, 30, 0}, {140, 0, 0}},
        {{60, 0, 0}, {55, 45, 0}, {55, 45, 0}, {140, 0, 0}},
        {{60, 0, 0}, {55, -45, 0}, {55, -45, 0}, {140, 0, 0}},
    };
    for (unsigned i = 0; i < sizeof(templates) / sizeof(templates[0]); ++i) {
        cr_stock_kdk_path_t path, offset;
        assert(cr_stock_exit_curve_chain(templates[i], 4, identity, .1f, &path));
        assert(cr_stock_kdk_offset(&path, 3.25f, &offset));
        static cr_stock_kdk_mesh_t strip;
        assert(cr_stock_kdk_strip(&path, &offset, 0x222222, &strip));
        cr_stock_kdk_point_t a = path.points[path.count - 2], b = path.points[path.count - 1];
        float length = hypotf(b.x - a.x, b.y - a.y);
        cr_stock_kdk_point_t tip = {b.x + 25 * (b.x - a.x) / length,
                                    b.y + 25 * (b.y - a.y) / length, 0};
        static cr_stock_kdk_arrow_t arrow;
        assert(cr_stock_arrow_from_parameters(&path, &tip, 6.5f, 14, 3, .3f, 0x61b2f0, &arrow));
    }
    cr_stock_exit_curve_t c = branches[0], saved = c, r;
    assert(!cr_stock_exit_curve_build(0, 0, 0, 0, identity, &c));
    assert(!cr_stock_exit_curve_build(0, 120, 180, 0, identity, &c));
    assert(!cr_stock_exit_curve_build(0, 120, NAN, 0, identity, &c));
    assert(!cr_stock_exit_curve_build(INFINITY, 120, 0, 0, identity, &c));
    float scaled[16];
    memcpy(scaled, identity, sizeof(scaled));
    scaled[0] = 2;
    assert(!cr_stock_exit_curve_build(0, 120, 0, 0, scaled, &c));
    assert(!cr_stock_exit_curve_split(&c, NAN, &c, &r));
    assert(!cr_stock_exit_curve_split(&c, .5f, &r, &r));
    assert(!memcmp(&c, &saved, sizeof(c)));
    assert(cr_stock_exit_curve_split(&c, .5f, &c, &r));
    cr_stock_kdk_path_t path = {0}, original = path;
    assert(!cr_stock_exit_curve_sample(&saved, .000000001f, &path));
    assert(!cr_stock_exit_curve_sample(&saved, NAN, &path));
    assert(!memcmp(&path, &original, sizeof(path)));
    cr_stock_exit_segment_t invalid[] = {{60, 0, 0}, {0, 30, 0}};
    assert(!cr_stock_exit_curve_chain(invalid, 2, identity, .1f, &path));
    assert(!memcmp(&path, &original, sizeof(path)));
    puts("Exit curves: 26 native vectors, 18 native arrow cuts, 359 mirrored bends and composed "
         "meshes passed");
    return 0;
}
