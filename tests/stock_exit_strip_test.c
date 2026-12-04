#include "../src/maneuver_render/stock_exit_strip.h"
#include "exit_curve_strip_native.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    for (size_t i = 0; i < sizeof(native_curve_strips) / sizeof(native_curve_strips[0]); ++i) {
        cr_stock_exit_curve_t c;
        for (unsigned j = 0; j < 4; ++j) {
            c.p[j] = (cr_stock_kdk_point_t){native_curve_strips[i].source[j][0],
                                            native_curve_strips[i].source[j][1], 0};
        }
        cr_stock_exit_strip_t mesh;
        const float *bounds = native_curve_strips[i].bounds;
        assert(cr_stock_exit_strip_compile(&c, native_curve_strips[i].depth, bounds[0], bounds[1],
                                           bounds[2], bounds[3], native_curve_strips[i].period,
                                           &mesh));
        assert(mesh.count == native_curve_strips[i].count);
        assert(mesh.index_count == (mesh.count - 1) * 6);
        for (unsigned j = 0; j < 2 * mesh.count; ++j) {
            assert(fabsf(mesh.positions[j].x - native_curve_strips[i].positions[j][0]) < .0003f);
            assert(fabsf(mesh.positions[j].y - native_curve_strips[i].positions[j][1]) < .0003f);
            assert(mesh.positions[j].z == native_curve_strips[i].positions[j][2]);
            assert(mesh.uv[j][0] == native_curve_strips[i].uvs[j][0]);
            assert(fabsf(mesh.uv[j][1] - native_curve_strips[i].uvs[j][1]) < .0001f);
        }
        assert(!memcmp(mesh.indices, native_curve_strips[i].indices,
                       mesh.index_count * sizeof(mesh.indices[0])));
        cr_stock_exit_curve_t shifted = c;
        assert(cr_stock_exit_curve_offset(&shifted, 0, 0, &shifted));
        assert(!memcmp(&shifted, &c, sizeof(c)));
        cr_stock_exit_strip_t saved = mesh;
        assert(!cr_stock_exit_strip_compile(&c, 1, -8, -8, 8, 8, 10, &mesh));
        assert(!cr_stock_exit_strip_compile(&c, 3, 8, -8, -8, 8, 10, &mesh));
        assert(!cr_stock_exit_strip_compile(&c, 3, 0, 0, 0, 0, 10, &mesh));
        assert(!cr_stock_exit_strip_compile(&c, 3, -8, -8, 8, 8, 0, &mesh));
        assert(!cr_stock_exit_strip_compile(&c, 3, -8, -8, 8, NAN, 10, &mesh));
        assert(!memcmp(&saved, &mesh, sizeof(mesh)));
        if (i == 12) {
            assert(!cr_stock_exit_strip_compile(&c, 3, 100, 100, 116.5f, 116.5f, 10, &mesh));
            assert(!memcmp(&saved, &mesh, sizeof(mesh)));
        }
        cr_stock_exit_curve_t degenerate = c, original = c;
        degenerate.p[1] = degenerate.p[0];
        assert(!cr_stock_exit_curve_offset(&degenerate, 1, 1, &original));
        assert(!memcmp(&original, &c, sizeof(c)));
    }
    puts("Exit strips: 19 native curved road/marking/taper meshes, UVs and index vectors passed");
    return 0;
}
