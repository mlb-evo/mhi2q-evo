/* Host adapter for preview_exit_road_scene.py: builds the production ExitView
 * scene of each general identifier on stdin (one per line) and prints its
 * layers and arrows projected by the scene camera, one JSON object per line.
 * Clip-space vertices keep w for perspective-correct texturing. Diagnostic
 * only: the original material programs do not run on the host. */
#include "../../src/maneuver_render/stock_exit_road_scene.h"
#include "../../src/maneuver_render/stock_original.h"
#include "../../src/common/navigation/exit_identifier.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
static cr_stock_exit_road_scene_t scene;
static void project(const float m[16], cr_stock_kdk_point_t p, float out[4]) {
    for (unsigned r = 0; r < 4; ++r) {
        out[r] = m[r] * p.x + m[4 + r] * p.y + m[8 + r] * p.z + m[12 + r];
    }
}
static void vertex(const float m[16], cr_stock_kdk_point_t p, const float *uv, float shade) {
    float c[4];
    project(m, p, c);
    printf("[%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.4f]", c[0], c[1], c[2], c[3], uv ? uv[0] : 0,
           uv ? uv[1] : 0, shade);
}
int main(void) {
    const cr_stock_exitview_resource_t *r = cr_stock_original_exitview_resources();
    const cr_stock_kdk_t *doc = cr_stock_original_exitview();
    char id[CP_EXIT_IDENTIFIER_CAPACITY + 2];
    if (!r || !doc) {
        return 1;
    }
    while (fgets(id, sizeof(id), stdin)) {
        id[strcspn(id, "\r\n")] = 0;
        if (!id[0]) {
            continue;
        }
        int ok = cr_stock_exit_road_scene(doc, id, r->width, r->height, &scene);
        printf("{\"id\":\"%s\",\"ok\":%d,\"width\":%d,\"height\":%d", id, ok, r->width, r->height);
        if (ok) {
            const float *m = scene.camera.view_projection;
            cr_stock_exit_scene_layer_t layers[CR_EXIT_SCENE_LAYERS];
            cr_stock_exit_road_scene_layers(&scene, layers);
            printf(",\"fog\":[%.3f,%.3f],\"layers\":[", scene.road.fog_start, scene.road.fog_end);
            for (unsigned l = 0; l < CR_EXIT_SCENE_LAYERS; ++l) {
                const cr_stock_exit_road_mesh_t *mesh = layers[l].mesh;
                printf("%s{\"texture\":%u,\"v\":[", l ? "," : "", layers[l].texture);
                for (unsigned i = 0; i < mesh->index_count; ++i) {
                    unsigned at = mesh->indices[i];
                    printf("%s", i ? "," : "");
                    vertex(m, mesh->positions[at], mesh->uv[at], 1);
                }
                printf("]}");
            }
            printf("],\"arrows\":[");
            const float *light = scene.road.light_direction;
            float length = sqrtf(light[0] * light[0] + light[1] * light[1] + light[2] * light[2]);
            for (unsigned a = 0; a < scene.arrow_count; ++a) {
                const cr_stock_kdk_arrow_t *arrow = &scene.arrows[a];
                printf("%s{\"color\":%u,\"v\":[", a ? "," : "", (unsigned)arrow->color);
                for (size_t i = 0; i < arrow->index_count; ++i) {
                    unsigned at = arrow->indices[i];
                    cr_stock_kdk_point_t n = arrow->normals[at];
                    float lit = -(n.x * light[0] + n.y * light[1] + n.z * light[2]) / length;
                    printf("%s", i ? "," : "");
                    vertex(m, arrow->vertices[at], NULL, lit > 0 ? lit : 0);
                }
                printf("]}");
            }
            printf("]");
        }
        printf("}\n");
    }
    return 0;
}
