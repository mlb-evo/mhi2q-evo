#include "fixtures/kdk_arrow_paths.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdlib.h>
#include <unistd.h>

typedef struct {
    float a[3], b[3];
    int direction;
} edge_t;
static route_mesh_t mesh;
static edge_t edges[RMESH_MAX_VERTS];

static int compare_point(const float *a, const float *b) {
    int i;
    for (i = 0; i < 3; ++i) {
        if (a[i] < b[i]) {
            return -1;
        }
        if (a[i] > b[i]) {
            return 1;
        }
    }
    return 0;
}
static int compare_edge(const void *a, const void *b) {
    const edge_t *x = a, *y = b;
    int c = compare_point(x->a, y->a);
    return c ? c : compare_point(x->b, y->b);
}
static double verify_mesh(const route_path_t *path) {
    double volume = 0;
    int i, j;
    assert(mesh.valid && mesh.vert_count > 0 && mesh.vert_count % 3 == 0);
    for (i = 0; i < mesh.vert_count; ++i) {
        const float *v = mesh.verts + 6 * i;
        for (j = 0; j < 6; ++j) {
            assert(isfinite(v[j]));
        }
        assert(fabsf(v[3] * v[3] + v[4] * v[4] + v[5] * v[5] - 1) < 1e-5f);
        assert(mesh.path_dist[i] >= 0 &&
               mesh.path_dist[i] <= path->total_length + CR_KDK_HEAD_LENGTH);
        const float *w = mesh.verts + 6 * (i - i % 3 + (i % 3 + 1) % 3);
        int direction = compare_point(v, w);
        assert(direction);
        memcpy(edges[i].a, direction < 0 ? v : w, 3 * sizeof(float));
        memcpy(edges[i].b, direction < 0 ? w : v, 3 * sizeof(float));
        edges[i].direction = direction;
    }
    for (i = 0; i < mesh.vert_count; i += 3) {
        const float *a = mesh.verts + 6 * i, *b = a + 6, *c = b + 6;
        double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
        double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
        double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        assert(nx * a[3] + ny * a[4] + nz * a[5] > 0);
        volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) + a[1] * (b[2] * c[0] - b[0] * c[2]) +
                   a[2] * (b[0] * c[1] - b[1] * c[0])) /
                  6.0;
    }
    qsort(edges, mesh.vert_count, sizeof(edges[0]), compare_edge);
    for (i = 0; i < mesh.vert_count; i += 2) {
        assert(i + 1 < mesh.vert_count && !compare_edge(edges + i, edges + i + 1));
        assert(edges[i].direction == -edges[i + 1].direction);
        assert(i + 2 == mesh.vert_count || compare_edge(edges + i, edges + i + 2));
    }
    assert(volume > 0);
    return volume;
}
int main(void) {
    route_path_t path;
    double right = 0;
    int fixture, i;
    assert(cp_log_start(STDERR_FILENO, "kdk-arrow-test") == 0);
    for (fixture = 0; fixture < 5; ++fixture) {
        fixture_path(&path, fixture);
        assert(cr_kdk_arrow_build(&path, &mesh));
        double volume = verify_mesh(&path);
        if (fixture == 1) {
            right = volume;
        }
        if (fixture == 2) {
            assert(fabs(volume - right) < 1e-7);
        }
        if (!fixture) {
            float min_y = 1, max_y = -1, max_x = 0, max_z = -1;
            int saw_shaft = 0, saw_top_shaft = 0;
            for (i = 0; i < mesh.vert_count; ++i) {
                const float *v = mesh.verts + 6 * i;
                min_y = fminf(min_y, v[1]);
                max_y = fmaxf(max_y, v[1]);
                max_x = fmaxf(max_x, v[0]);
                max_z = fmaxf(max_z, v[2]);
                if (fabsf(v[0] - 0.07f) < 1e-6f && fabsf(v[2] + 0.75f) < 1e-6f) {
                    saw_shaft = 1;
                }
                if (fabsf(v[0] - 0.0583333333f) < 1e-6f && fabsf(v[1] - 0.07f) < 1e-6f) {
                    saw_top_shaft = 1;
                }
            }
            assert(fabsf(min_y - 0.0233333333f) < 1e-6f);
            assert(fabsf(max_y - 0.07f) < 1e-6f);
            assert(fabsf(max_x - 0.14f) < 1e-6f && fabsf(max_z - 0.94f) < 1e-6f);
            assert(saw_shaft && saw_top_shaft);
        }
    }
    memset(&path, 0, sizeof(path));
    for (i = 0; i < CR_KDK_MAX_PATH_POINTS; ++i) {
        fixture_point(&path, 0, -0.75f + 1.2f * i / (CR_KDK_MAX_PATH_POINTS - 1));
    }
    assert(cr_kdk_arrow_build(&path, &mesh));
    verify_mesh(&path);
    assert(mesh.vert_count <= RMESH_MAX_VERTS);
    fixture_path(&path, 0);
    path.px[1] = path.px[0];
    path.py[1] = path.py[0];
    assert(!cr_kdk_arrow_build(&path, &mesh) && !mesh.valid && !mesh.vert_count);
    fixture_path(&path, 0);
    path.dist[1] = 0;
    assert(!cr_kdk_arrow_build(&path, &mesh));
    fixture_path(&path, 0);
    path.px[0] = NAN;
    assert(!cr_kdk_arrow_build(&path, &mesh));
    fixture_path(&path, 0);
    path.pt_count = CR_KDK_MAX_PATH_POINTS + 1;
    assert(!cr_kdk_arrow_build(&path, &mesh));
    memset(&path, 0, sizeof(path));
    fixture_point(&path, -0.5f, -0.5f);
    fixture_point(&path, 0.5f, 0.5f);
    fixture_point(&path, -0.5f, 0.5f);
    fixture_point(&path, 0.5f, -0.5f);
    assert(!cr_kdk_arrow_build(&path, &mesh));
    assert(!cr_kdk_arrow_build(NULL, &mesh));
    assert(!cr_kdk_arrow_build(&path, NULL));
    cp_log_puts("KDK arrow: proportions, winding, closed edges, source distances and invalid "
                "inputs passed\n");
    cp_log_stop();
    return 0;
}
