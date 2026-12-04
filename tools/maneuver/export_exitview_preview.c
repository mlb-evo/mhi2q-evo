/* Offline geometry export. JSON is data output; diagnostics use async_log.
 * Straight and single exits use the complete constant-lane scene compiler.
 * Bifurcation/linked cards are demonstration compositions, not live admission
 * or full topology-controller emulation. No firmware process or network IO. */
#include "../../src/maneuver_render/stock_exit_scene.h"
#include "../../src/maneuver_render/stock_exit_axis.h"
#include "../../src/maneuver_render/stock_exit_strip.h"
#include "../../src/common/async_log.h"
#include "../../src/carplay_manager/navigation/view_selection.h"
#include "../../src/common/iap2/route_guidance.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
enum {
    WIDTH = 328,
    HEIGHT = 153,
    /* Explicit resolved native direction inputs for these preview fixtures. */
    PREVIEW_LEFT_EXIT_DIRECTION = 6,
    PREVIEW_RIGHT_EXIT_DIRECTION = 10
};
static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
static FILE *output;
static int mesh_count;
static cr_stock_exit_single_scene_t straight;
static cr_stock_kdk_arrow_t arrow_mesh;
static float value(const cr_stock_kdk_t *doc, const char *name) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    return e && e->count == 1 ? e->numbers[0] : NAN;
}
static void floats(const float *values, size_t count) {
    fputc('[', output);
    for (size_t i = 0; i < count; ++i) {
        fprintf(output, "%s%.9g", i ? "," : "", values[i]);
    }
    fputc(']', output);
}
static void begin_mesh(int texture, unsigned color) {
    fprintf(output, "%s{\"texture\":%d,\"color\":%u,", mesh_count++ ? "," : "", texture, color);
}
static void positions(const cr_stock_kdk_point_t *p, size_t count) {
    fputs("\"positions\":[", output);
    for (size_t i = 0; i < count; ++i) {
        fprintf(output, "%s%.9g,%.9g,%.9g", i ? "," : "", p[i].x, p[i].y, p[i].z);
    }
    fputc(']', output);
}
static void indices(const unsigned short *p, size_t count) {
    fputs(",\"indices\":[", output);
    for (size_t i = 0; i < count; ++i) {
        fprintf(output, "%s%u", i ? "," : "", p[i]);
    }
    fputs("]}", output);
}
static void arrow(const cr_stock_kdk_arrow_t *mesh) {
    begin_mesh(-1, mesh->color);
    positions(mesh->vertices, mesh->vertex_count);
    fputs(",\"normals\":[", output);
    for (size_t i = 0; i < mesh->vertex_count; ++i) {
        fprintf(output, "%s%.9g,%.9g,%.9g", i ? "," : "", mesh->normals[i].x, mesh->normals[i].y,
                mesh->normals[i].z);
    }
    fputc(']', output);
    indices(mesh->indices, mesh->index_count);
}
static void strip(const cr_stock_exit_strip_t *mesh, unsigned texture) {
    begin_mesh((int)texture, 0xffffff);
    positions(mesh->positions, 2 * mesh->count);
    fputs(",\"uv\":", output);
    floats(&mesh->uv[0][0], 4 * mesh->count);
    indices(mesh->indices, mesh->index_count);
}
static int road(const cr_stock_kdk_t *doc, const cr_stock_exit_axis_t *axis, unsigned lanes) {
    float lane = value(doc, "LaneWidth"), border = value(doc, "BorderMarkingWidth");
    float pitch = lane + 2 * border;
    for (unsigned texture = 0; texture < CR_EXIT_TEXTURES; ++texture) {
        float period = value(doc, texture == CR_EXIT_ROAD   ? "RoadPatternLength"
                                  : texture == CR_EXIT_DASH ? "BetweenMarkingPatternLength"
                                                            : "BorderMarkingPatternLength");
        for (unsigned i = 0; i < axis->count; ++i) {
            const cr_stock_exit_axis_segment_t *s = &axis->segments[i];
            unsigned bands = texture == CR_EXIT_ROAD   ? lanes
                             : texture == CR_EXIT_DASH ? lanes - 1
                                                       : 2;
            for (unsigned j = 0; j < bands; ++j) {
                float lower, upper;
                if (texture == CR_EXIT_ROAD) {
                    lower = j * pitch - lane * .5f;
                    upper = lower + lane;
                } else if (texture == CR_EXIT_DASH) {
                    lower = j * pitch + lane * .5f;
                    upper = lower + 2 * border;
                } else if (!j) {
                    upper = -lane * .5f;
                    lower = upper - border;
                } else {
                    lower = (lanes - 1) * pitch + lane * .5f;
                    upper = lower + border;
                }
                cr_stock_exit_strip_t mesh;
                if (!cr_stock_exit_strip_compile(&s->curve, s->depth, lower, lower, upper, upper,
                                                 period, &mesh)) {
                    return 0;
                }
                strip(&mesh, texture);
            }
        }
    }
    return 1;
}
static int append(cr_stock_kdk_path_t *path, cr_stock_kdk_point_t p) {
    if (path->count && !memcmp(&path->points[path->count - 1], &p, sizeof(p))) {
        return 1;
    }
    if (path->count == CR_STOCK_KDK_MAX_POINTS) {
        return 0;
    }
    path->points[path->count++] = p;
    return 1;
}
static int route_part(cr_stock_kdk_path_t *body, const cr_stock_exit_curve_t *c, unsigned depth) {
    cr_stock_kdk_path_t samples;
    if (!cr_stock_exit_curve_native_sample(c, depth, &samples)) {
        return 0;
    }
    for (size_t i = 0; i < samples.count; ++i) {
        if (!append(body, samples.points[i])) {
            return 0;
        }
    }
    return 1;
}
static int route_arrow(const cr_stock_kdk_t *doc, cr_stock_kdk_path_t *body,
                       const cr_stock_exit_axis_t *axis, float length) {
    cr_stock_exit_curve_arrow_t cut;
    int found = 0;
    for (unsigned i = 0; i < axis->count; ++i) {
        const cr_stock_exit_axis_segment_t *s = &axis->segments[i];
        if (length >= s->nominal_length) {
            if (!route_part(body, &s->curve, s->depth)) {
                return 0;
            }
            length -= s->nominal_length;
        } else {
            if (!cr_stock_exit_curve_arrow_cut(&s->curve, s->depth, s->nominal_length, length,
                                               value(doc, "ArrowHeadLength"), &cut) ||
                !route_part(body, &cut.shaft, s->depth)) {
                return 0;
            }
            found = 1;
            break;
        }
    }
    const cr_stock_kdk_entry_t *color = cr_stock_kdk_find(doc, "RecommendedArrowFillColor");
    if (!found || !color ||
        !cr_stock_arrow_from_parameters(body, &cut.head.p[3], value(doc, "ArrowLineWidth"),
                                        value(doc, "ArrowHeadWidth"), value(doc, "ArrowHeight"),
                                        value(doc, "ArrowBevelRadius"), color->colors[0],
                                        &arrow_mesh)) {
        return 0;
    }
    arrow(&arrow_mesh);
    return 1;
}
static void scene_begin(const char *id, const char *title, const char *status,
                        const cr_stock_kdk_camera_t *camera) {
    fprintf(output, "{\"id\":\"%s\",\"title\":\"%s\",\"status\":\"%s\",\"mvp\":", id, title,
            status);
    floats(camera->view_projection, 16);
    fputs(",\"meshes\":[", output);
    mesh_count = 0;
}

static int prefix(const cr_stock_kdk_t *doc, float x, unsigned lanes, cr_stock_exit_axis_t *out,
                  cr_stock_kdk_path_t *body, float frame[16]) {
    float length =
        value(doc, "EntranceLength") + value(doc, "Shoulder1Length") + value(doc, "Ramp1Length");
    float parent[16];
    memcpy(parent, identity, sizeof(parent));
    parent[3] = x;
    memset(out, 0, sizeof(*out));
    if (!cr_stock_exit_curve_build(0, length, 0, 0, parent, &out->segments[0].curve)) {
        return 0;
    }
    out->count = 1;
    out->segments[0].nominal_length = length;
    if (!road(doc, out, lanes) || !cr_stock_exit_curve_end_frame(&out->segments[0].curve, frame)) {
        return 0;
    }
    body->count = 0;
    return route_part(body, &out->segments[0].curve, 0);
}
static int fan_scene(const cr_stock_kdk_t *doc, const cp_exit_lane_fan_t *fan, const char *id,
                     const char *title, const char *status) {
    if (!cr_stock_exit_fan_compile(doc, fan, WIDTH, HEIGHT, &straight)) {
        return 0;
    }
    scene_begin(id, title, status, &straight.camera);
    for (unsigned i = 0; i < straight.surface_count; ++i) {
        const cr_stock_exit_surface_t *surface = &straight.surfaces[i];
        begin_mesh((int)surface->texture, 0xffffff);
        positions(surface->mesh.positions, surface->mesh.vertex_count);
        fputs(",\"uv\":", output);
        floats(&surface->mesh.uv[0][0], 2 * surface->mesh.vertex_count);
        indices(surface->mesh.indices, surface->mesh.index_count);
    }
    for (unsigned i = 0; i < straight.count; ++i) {
        arrow(&straight.arrows[i]);
    }
    const cr_stock_exit_route_t *route = &straight.routes[0];
    fprintf(output,
            "],\"productionLanes\":%u,\"laneOrigins\":[%.9g,%.9g],"
            "\"productionShaftTip\":[%.9g,%.9g],\"laneDirections\":[",
            fan->count, fan->entrance_origin, fan->outgoing_origin,
            route->body.points[route->body.count - 1].y, route->tip.y);
    for (unsigned i = 0; i < fan->count; ++i) {
        fprintf(output, "%s%u", i ? "," : "", fan->directions[i]);
    }
    fprintf(output, "],\"laneSecondary\":[");
    for (unsigned i = 0; i < fan->count; ++i) {
        fprintf(output, "%s%u", i ? "," : "", fan->secondary[i]);
    }
    fprintf(output, "],\"arrowCount\":%u,\"recommendedMask\":%u}", straight.count,
            fan->recommended);
    return 1;
}
/* Actual manager resolvers and scene transport, followed by the same fan
 * compiler as graphics. Input angles/roles below are explicit phone fixtures. */
static int shared_scene(const cr_stock_kdk_t *doc, int side, int take_exit, const char *id,
                        const char *title) {
    cr_lane_guidance_t lanes = {0};
    cp_exit_lane_fan_t fan = {0}, received = {0};
    static cp_scene_decision_t decision, decoded;
    static unsigned char wire[CP_SCENE_MAX_BYTES];
    unsigned shared = side < 0 ? 0 : 1;
    lanes.count = 2;
    lanes.showing = lanes.complete = 1;
    for (unsigned i = 0; i < lanes.count; ++i) {
        lanes.lanes[i].position = i;
        lanes.lanes[i].status = !take_exit || i == shared ? CR_LANE_RECOMMENDED : CR_LANE_POSSIBLE;
        lanes.lanes[i].primary = 0;
        lanes.lanes[i].angle_count = 1;
    }
    lanes.lanes[shared].angle_count = 2;
    lanes.lanes[shared].angles[1] = side;
    unsigned type = !take_exit ? IAP2_RGD_MT_FOLLOW_ROAD
                    : side < 0 ? IAP2_RGD_MT_HIGHWAY_OFF_RAMP_LEFT
                               : IAP2_RGD_MT_HIGHWAY_OFF_RAMP_RIGHT;
    if (!cp_guidance_resolve_fan(type, 1, take_exit ? side : 0, &lanes, &fan)) {
        return 0;
    }
    memset(&decision, 0, sizeof(decision));
    decision.active = decision.route = decision.maneuver = 1;
    decision.view = CP_VIEW_EXIT;
    decision.available_views = CP_VIEW_AVAILABLE(CP_VIEW_EXIT);
    decision.lanes = lanes;
    decision.exit_direction = fan.selected;
    decision.exit_recommended = fan.recommended;
    memcpy(decision.exit_directions, fan.directions, sizeof(fan.directions));
    memcpy(decision.exit_secondary, fan.secondary, sizeof(fan.secondary));
    if (!cp_guidance_resolve_diagram(take_exit ? side : 0, NULL, 0, &lanes, &decision.diagram)) {
        return 0;
    }
    size_t bytes = cp_scene_encode(&decision, wire, sizeof(wire));
    if (!bytes || !cp_scene_decode(wire, bytes, &decoded)) {
        return 0;
    }
    received.count = decoded.lanes.count;
    received.recommended = decoded.exit_recommended;
    received.selected = decoded.exit_direction;
    memcpy(received.directions, decoded.exit_directions, sizeof(received.directions));
    memcpy(received.secondary, decoded.exit_secondary, sizeof(received.secondary));
    return fan_scene(doc, &received, id, title, "shared");
}
/* Explicit prepared-row fixtures. The live manager currently has no source
 * for these endpoint width rules; these cards do not claim live admission. */
static int lane_layout_scene(const cr_stock_kdk_t *doc, unsigned edge_rule, int opening,
                             unsigned direction, const char *id, const char *title) {
    cp_exit_lane_layout_t layout = {0};
    layout.count = 3;
    layout.direction = direction;
    unsigned edge = edge_rule == CP_EXIT_WIDTH_LANE_THEN_GAP ? layout.count - 1 : 0;
    unsigned neighbor = edge ? edge - 1 : 1;
    layout.recommended = 1u << (opening ? edge : neighbor);
    for (unsigned i = 0; i < layout.count; ++i) {
        layout.entrance[i] = layout.outgoing[i] = (float)i;
    }
    if (opening) {
        layout.entrance_width[edge] = edge_rule;
        layout.entrance[edge] = (float)neighbor;
    } else {
        layout.outgoing_width[edge] = edge_rule;
        layout.outgoing[edge] = (float)neighbor;
    }
    if (!cr_stock_exit_lane_layout_compile(doc, &layout, WIDTH, HEIGHT, &straight)) {
        return 0;
    }
    scene_begin(id, title, "lane-layout", &straight.camera);
    for (unsigned i = 0; i < straight.surface_count; ++i) {
        const cr_stock_exit_surface_t *surface = &straight.surfaces[i];
        begin_mesh((int)surface->texture, 0xffffff);
        positions(surface->mesh.positions, surface->mesh.vertex_count);
        fputs(",\"uv\":", output);
        floats(&surface->mesh.uv[0][0], 2 * surface->mesh.vertex_count);
        indices(surface->mesh.indices, surface->mesh.index_count);
    }
    for (unsigned i = 0; i < straight.count; ++i) {
        arrow(&straight.arrows[i]);
    }
    fprintf(
        output,
        "],\"entranceLanes\":%u,\"outgoingLanes\":%u,\"arrowCount\":%u,\"liveAdmission\":false}",
        opening ? layout.count - 1 : layout.count, opening ? layout.count : layout.count - 1,
        straight.count);
    return 1;
}
static int single_group_scene(const cr_stock_kdk_t *doc, unsigned direction,
                              const cp_exit_lane_group_t *group, const char *id, const char *title,
                              const char *status) {
    cp_exit_lane_fan_t fan = {0};
    fan.count = group->count;
    fan.recommended = group->recommended;
    fan.entrance_origin = group->entrance_origin;
    fan.outgoing_origin = group->outgoing_origin;
    if (fan.count > CR_LANE_CAPACITY) {
        return 0;
    }
    for (unsigned i = 0; i < fan.count; ++i) {
        fan.directions[i] = direction;
    }
    return fan_scene(doc, &fan, id, title, status);
}
static int single_scene(const cr_stock_kdk_t *doc, unsigned direction, unsigned lanes,
                        unsigned mask, const char *id, const char *title, const char *status) {
    const cp_exit_lane_group_t group = {lanes, mask, 0, 0};
    return single_group_scene(doc, direction, &group, id, title, status);
}
static int complex_scene(const cr_stock_kdk_t *doc, unsigned which) {
    static const char *const names[] = {"left-exit", "right-exit", "bifurcation", "linked"};
    static const char *const titles[] = {"Левый съезд", "Правый съезд", "Развилка",
                                         "Связанные манёвры"};
    cr_stock_kdk_path_t body;
    cr_stock_exit_axis_t entry, first, second;
    float frame[16], angle;
    cr_stock_kdk_camera_t camera;
    float center =
        which == 2 ? (value(doc, "LaneWidth") + 2 * value(doc, "BorderMarkingWidth")) * .5f : 0;
    if (!cr_stock_exitview_camera(doc, center, WIDTH, HEIGHT, &camera)) {
        return 0;
    }
    scene_begin(names[which], titles[which], "composition", &camera);
    unsigned branches = which == 2 ? 2 : 1;
    for (unsigned branch = 0; branch < branches; ++branch) {
        float x = branch ? value(doc, "LaneWidth") + 2 * value(doc, "BorderMarkingWidth") : 0;
        if (!prefix(doc, x, 1, &entry, &body, frame)) {
            return 0;
        }
        if (which == 2) {
            if (!cr_stock_exit_bifurcation_angle(doc,
                                                 branch ? CP_EXIT_DIRECTION_BIFURCATION_RIGHT
                                                        : CP_EXIT_DIRECTION_BIFURCATION_LEFT,
                                                 &angle) ||
                !cr_stock_exit_axis_bifurcation(doc, angle, frame, &first)) {
                return 0;
            }
        } else {
            if (!cr_stock_exit_direction_angle(
                    doc, which == 0 ? PREVIEW_LEFT_EXIT_DIRECTION : PREVIEW_RIGHT_EXIT_DIRECTION,
                    &angle)) {
                return 0;
            }
            if (which == 3) {
                if (!cr_stock_exit_axis_linked_entry(doc, angle, frame, &first)) {
                    return 0;
                }
            } else if (!cr_stock_exit_axis_single(doc, angle, frame, &first)) {
                return 0;
            }
        }
        if (!road(doc, &first, 1)) {
            return 0;
        }
        if (which == 3) {
            for (unsigned i = 0; i < first.count; ++i) {
                if (!route_part(&body, &first.segments[i].curve, first.segments[i].depth)) {
                    return 0;
                }
            }
            if (!cr_stock_exit_curve_end_frame(&first.segments[first.count - 1].curve, frame) ||
                !cr_stock_exit_direction_angle(doc, PREVIEW_LEFT_EXIT_DIRECTION, &angle) ||
                !cr_stock_exit_axis_linked_exit(doc, angle, frame, &second) ||
                !road(doc, &second, 1) ||
                !route_arrow(doc, &body, &second, value(doc, "ArrowLength"))) {
                return 0;
            }
        } else if (!route_arrow(doc, &body, &first, value(doc, "ArrowLength"))) {
            return 0;
        }
    }
    fputs("]}", output);
    return 1;
}
int main(int argc, char **argv) {
    cr_stock_blob_t blob = {0};
    cr_stock_kdk_t *doc = NULL;
    int ok = 0;
    if (cp_log_start(STDERR_FILENO, "exitview-preview") < 0) {
        return 1;
    }
    if (argc != 3 || !cr_stock_resource_read(argv[1], "exitviewconfig_210x153.evx", &blob) ||
        !cr_stock_kdk_parse(blob.data, blob.size, &doc)) {
        goto done;
    }
    cr_stock_kdk_camera_t check;
    if (!cr_stock_exitview_camera(doc, 0, WIDTH, HEIGHT, &check)) {
        goto done;
    }
    output = fopen(argv[2], "w");
    if (!output) {
        goto done;
    }
    fprintf(output, "{\"width\":328,\"height\":153,\"ambient\":%.9g,\"fog\":[%.9g,%.9g],\"light\":",
            value(doc, "ArrowAmbientFactor"), value(doc, "FogStart"), value(doc, "FogEnd"));
    const cr_stock_kdk_entry_t *light = cr_stock_kdk_find(doc, "LightDirection");
    if (!light || light->count != 3) {
        goto done;
    }
    floats(light->numbers, 3);
    fputs(",\"scenes\":[", output);
    if (!single_scene(doc, CP_EXIT_DIRECTION_STRAIGHT, 2, 2, "straight-two", "Прямая · две полосы",
                      "production")) {
        goto done;
    }
    fputc(',', output);
    if (!single_scene(doc, CP_EXIT_DIRECTION_STRAIGHT, 3, 4, "straight-three",
                      "Прямая · три полосы", "production")) {
        goto done;
    }
    const cp_exit_lane_fan_t right_exit = {
        3,
        4,
        {CP_EXIT_DIRECTION_STRAIGHT, CP_EXIT_DIRECTION_STRAIGHT, CP_EXIT_DIRECTION_BIFURCATION_RIGHT},
        0,
        0,
        {0},
        0};
    const cp_exit_lane_fan_t left_exit = {
        3,
        1,
        {CP_EXIT_DIRECTION_BIFURCATION_LEFT, CP_EXIT_DIRECTION_STRAIGHT, CP_EXIT_DIRECTION_STRAIGHT},
        0,
        0,
        {0},
        0};
    cp_exit_lane_fan_t pass_exit = right_exit;
    pass_exit.recommended = 3;
    const cp_exit_lane_fan_t both_exits = {4,
                                           6,
                                           {CP_EXIT_DIRECTION_BIFURCATION_LEFT,
                                            CP_EXIT_DIRECTION_STRAIGHT, CP_EXIT_DIRECTION_STRAIGHT,
                                            CP_EXIT_DIRECTION_BIFURCATION_RIGHT},
                                           0,
                                           0,
                                           {0},
                                           0};
    fputc(',', output);
    if (!fan_scene(doc, &right_exit, "straight-right-exit", "Две прямо + правый съезд", "side")) {
        goto done;
    }
    fputc(',', output);
    if (!fan_scene(doc, &left_exit, "left-exit-straight", "Левый съезд + две прямо", "side")) {
        goto done;
    }
    fputc(',', output);
    if (!fan_scene(doc, &pass_exit, "straight-past-exit", "Прямо мимо правого съезда", "side")) {
        goto done;
    }
    fputc(',', output);
    if (!fan_scene(doc, &both_exits, "both-side-exits", "Прямо и съезды с обеих сторон", "side")) {
        goto done;
    }
    fputc(',', output);
    if (!single_scene(doc, PREVIEW_LEFT_EXIT_DIRECTION, 1, 1, "left-exit", "Левый съезд",
                      "single")) {
        goto done;
    }
    fputc(',', output);
    if (!single_scene(doc, PREVIEW_RIGHT_EXIT_DIRECTION, 1, 1, "right-exit", "Правый съезд",
                      "single")) {
        goto done;
    }
    fputc(',', output);
    if (!shared_scene(doc, -45, 1, "shared-left-exit", "Общая полоса · левый съезд")) {
        goto done;
    }
    fputc(',', output);
    if (!shared_scene(doc, 45, 1, "shared-right-exit", "Общая полоса · правый съезд")) {
        goto done;
    }
    fputc(',', output);
    if (!shared_scene(doc, -45, 0, "shared-left-straight",
                      "Общая полоса · прямо мимо левого съезда")) {
        goto done;
    }
    fputc(',', output);
    if (!shared_scene(doc, 45, 0, "shared-right-straight",
                      "Общая полоса · прямо мимо правого съезда")) {
        goto done;
    }
    fputc(',', output);
    if (!lane_layout_scene(doc, CP_EXIT_WIDTH_LANE_THEN_GAP, 1, CP_EXIT_DIRECTION_STRAIGHT,
                           "lane-opens-right", "Добавление полосы справа · 2 → 3")) {
        goto done;
    }
    fputc(',', output);
    if (!lane_layout_scene(doc, CP_EXIT_WIDTH_GAP_THEN_LANE, 1, CP_EXIT_DIRECTION_STRAIGHT,
                           "lane-opens-left", "Добавление полосы слева · 2 → 3")) {
        goto done;
    }
    fputc(',', output);
    if (!lane_layout_scene(doc, CP_EXIT_WIDTH_LANE_THEN_GAP, 0, CP_EXIT_DIRECTION_STRAIGHT,
                           "lane-closes-right", "Окончание полосы справа · 3 → 2")) {
        goto done;
    }
    fputc(',', output);
    if (!lane_layout_scene(doc, CP_EXIT_WIDTH_GAP_THEN_LANE, 0, CP_EXIT_DIRECTION_STRAIGHT,
                           "lane-closes-left", "Окончание полосы слева · 3 → 2")) {
        goto done;
    }
    fputc(',', output);
    if (!lane_layout_scene(doc, CP_EXIT_WIDTH_LANE_THEN_GAP, 1, PREVIEW_RIGHT_EXIT_DIRECTION,
                           "lane-opens-right-bend", "Расширение перед правым изгибом")) {
        goto done;
    }
    fputc(',', output);
    if (!lane_layout_scene(doc, CP_EXIT_WIDTH_GAP_THEN_LANE, 1, PREVIEW_LEFT_EXIT_DIRECTION,
                           "lane-opens-left-bend", "Расширение перед левым изгибом")) {
        goto done;
    }
    const cp_exit_lane_group_t shift_right = {2, 3, 0, 1};
    const cp_exit_lane_group_t shift_left = {2, 3, 1, 0};
    fputc(',', output);
    if (!single_group_scene(doc, CP_EXIT_DIRECTION_STRAIGHT, &shift_right, "shift-right",
                            "Сдвиг двух полос вправо", "transition")) {
        goto done;
    }
    fputc(',', output);
    if (!single_group_scene(doc, PREVIEW_LEFT_EXIT_DIRECTION, &shift_left, "shift-left-exit",
                            "Сдвиг влево перед съездом", "transition")) {
        goto done;
    }
    for (unsigned i = 2; i < 4; ++i) {
        fputc(',', output);
        if (!complex_scene(doc, i)) {
            cp_log_printf("Composition %u rejected\n", i);
            goto done;
        }
    }
    fputs("]}\n", output);
    ok = !ferror(output);
done:
    if (output && fclose(output) != 0) {
        ok = 0;
    }
    if (!ok) {
        cp_log_puts("Preview export failed; partial output is unusable\n");
    }
    cr_stock_kdk_free(doc);
    cr_stock_blob_free(&blob);
    cp_log_stop();
    return ok ? 0 : 1;
}
