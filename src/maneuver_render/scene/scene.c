#include "../stock_road_geometry.h"
#include "scene_internal.h"
#include "../stock_route_geometry.h"
#include "../render.h"

struct cr_scene {
    cr_scene_display_list_t display;
    cr_scene_builder_t *builder;
    cr_scene_input_t input;
    cr_scene_view_t view;
    cr_scene_info_t info;
    route_path_t route;
    bool ready;
};

int cr_scene_project_bounds(const cr_scene_t *s, const float *m, float *b, float *exit) {
    if (!s || !s->ready || !m || !b || !exit || s->input.maneuver.icon == ICON_NONE)
        return 0;
    const cr_scene_builder_t *builder = s->builder;
    b[0] = b[1] = exit[0] = exit[1] = 1e6f;
    b[2] = b[3] = exit[2] = exit[3] = -1e6f;
    for (int i = 0; i < builder->mesh.vert_count; ++i) {
        const float *v = builder->mesh.verts + i * 6;
        bool head = builder->mesh.path_dist[i] >= builder->path.total_length - .06f;
        if (v[2] < -.38f && !head)
            continue;
        float x = v[0] - builder->camera_x, z = v[2] - builder->camera_y;
        float w = m[3] * x + m[7] * v[1] + m[11] * z + m[15];
        if (!isfinite(w) || w <= 1e-6f)
            return 0;
        float sx = (1 + (m[0] * x + m[4] * v[1] + m[8] * z + m[12]) / w) * 164;
        float sy = (1 - (m[1] * x + m[5] * v[1] + m[9] * z + m[13]) / w) * 90.5f;
        if (!isfinite(sx) || !isfinite(sy))
            return 0;
        b[0] = fminf(b[0], sx);
        b[1] = fminf(b[1], sy);
        b[2] = fmaxf(b[2], sx);
        b[3] = fmaxf(b[3], sy);
        if (head) {
            exit[0] = fminf(exit[0], sx);
            exit[1] = fminf(exit[1], sy);
            exit[2] = fmaxf(exit[2], sx);
            exit[3] = fmaxf(exit[3], sy);
        }
    }
    return b[0] <= b[2] && exit[0] <= exit[2];
}

static bool same_maneuver(const maneuver_state_t *a, const maneuver_state_t *b) {
    return a->icon == b->icon && a->exit_angle == b->exit_angle && a->direction == b->direction &&
           a->driving_side == b->driving_side && a->bap_geometry == b->bap_geometry &&
           a->junction_angle_count == b->junction_angle_count &&
           !memcmp(a->junction_angles, b->junction_angles, a->junction_angle_count * sizeof(float));
}
static bool same_input(const cr_scene_input_t *a, const cr_scene_input_t *b) {
    return a->generation == b->generation && a->route_generation == b->route_generation &&
           a->maneuver_generation == b->maneuver_generation && a->map_key == b->map_key &&
           a->road_style.valid == b->road_style.valid &&
           a->road_style.road_class == b->road_style.road_class && same_maneuver(&a->maneuver, &b->maneuver);
}

cr_scene_t *cr_scene_create(void) {
    cr_scene_t *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->builder = calloc(1, sizeof(*s->builder));
    if (!s->builder) {
        free(s);
        return NULL;
    }
    return s;
}
void cr_scene_destroy(cr_scene_t *s) {
    if (!s)
        return;
    free(s->builder);
    free(s);
}

void cr_scene_configure_provider(maneuver_scene_provider_t *provider) {
    if (!provider)
        return;
    provider->route_base_y = cr_stock_route_base_y();
    provider->route_top_y = cr_stock_route_top_y();
}

int cr_scene_prepare(cr_scene_t *s, const cr_scene_input_t *input, const cr_scene_view_t *view) {
    if (!s)
        return 0;
    if (!input || !view) {
        s->ready = false;
        return 0;
    }
    bool was_ready = s->ready;
    s->ready = false;
    if (input->maneuver.icon < ICON_NONE || input->maneuver.icon >= ICON_COUNT ||
        !isfinite(input->maneuver.exit_angle) || fabsf(input->maneuver.exit_angle) > 180 ||
        input->maneuver.junction_angle_count < 0 ||
        input->maneuver.junction_angle_count > MAX_JUNCTION_ANGLES)
        return 0;
    for (int i = 0; i < 16; ++i)
        if (!isfinite(view->projection[i]))
            return 0;
    for (int i = 0; i < input->maneuver.junction_angle_count; ++i)
        if (!isfinite(input->maneuver.junction_angles[i]) || fabsf(input->maneuver.junction_angles[i]) > 180)
            return 0;
    if (view->projection[15] <= 1e-6f)
        return 0;
    cr_scene_input_t normalized = *input;
    if (!normalized.map || !normalized.route_generation || !normalized.maneuver_generation ||
        normalized.map->route_generation != normalized.route_generation ||
        normalized.map->maneuver_generation != normalized.maneuver_generation ||
        normalized.map->icon != (unsigned)normalized.maneuver.icon ||
        (normalized.maneuver.icon != ICON_TURN && normalized.maneuver.icon != ICON_APPROACH) ||
        !normalized.map->key) {
        normalized.map = NULL;
        normalized.map_key = 0;
    } else
        normalized.map_key = normalized.map->key;
    if (!normalized.road_style.valid || !cr_stock_road_is_straight(&normalized.maneuver) ||
        !normalized.route_generation || !normalized.maneuver_generation ||
        normalized.road_style.route_generation != normalized.route_generation ||
        normalized.road_style.maneuver_generation != normalized.maneuver_generation ||
        !normalized.road_style.source_epoch || !normalized.road_style.fix_ms ||
        normalized.road_style.road_class >= CR_STOCK_KDK_ROAD_CLASSES || normalized.map) {
        memset(&normalized.road_style, 0, sizeof(normalized.road_style));
    }
    if (was_ready && same_input(&s->input, &normalized) && s->view.compact == view->compact &&
        !memcmp(s->view.projection, view->projection, sizeof(view->projection))) {
        s->input.road_style = normalized.road_style;
        s->ready = true;
        return 1;
    }
    cr_scene_builder_t *b = s->builder;
    cr_scene_builder_reset(b, &s->display, view->projection);
    const maneuver_state_t *m = &normalized.maneuver;
    cr_scene_kind_t kind = CR_SCENE_ROAD;
    cr_scene_fallback_t fallback = CR_SCENE_FALLBACK_NONE;
    const char *psf_failure = normalized.map ? cr_scene_compile_psf(b, normalized.map) : NULL;
    if (normalized.map && !psf_failure) {
        kind = CR_SCENE_PSF;
    } else {
        if (normalized.map) {
            fallback = CR_SCENE_FALLBACK_GEOMETRY;
            cr_scene_builder_reset(b, &s->display, view->projection);
        }
        cr_scene_compile_road(b, m,
                              normalized.road_style.valid ? normalized.road_style.road_class
                                                          : CR_STOCK_ROAD_DEFAULT_CLASS);
    }
    if (b->failed || s->display.overflow || (!b->mesh.valid && m->icon != ICON_NONE)) {
        return 0;
    }
    s->route = b->path;
    for (int i = 0; i < s->route.seg_count; ++i) {
        route_seg_t *seg = &s->route.segs[i];
        seg->x0 -= b->camera_x;
        seg->x1 -= b->camera_x;
        seg->cx -= b->camera_x;
        seg->y0 -= b->camera_y;
        seg->y1 -= b->camera_y;
        seg->cy -= b->camera_y;
    }
    s->route.arrow_x -= b->camera_x;
    s->route.arrow_y -= b->camera_y;
    s->route.junction_x -= b->camera_x;
    s->route.junction_y -= b->camera_y;
    rpath_densify(&s->route);
    cr_scene_info_t *d = &s->info;
    d->kind = kind;
    d->road_class_verified = normalized.road_style.valid;
    d->road_class =
        normalized.road_style.valid ? normalized.road_style.road_class : CR_STOCK_ROAD_DEFAULT_CLASS;
    d->route_elevation = b->route_elevation;
    d->arrow_scale = rpath_arrow_scale_at(&b->path, 0);
    d->entry_road_reach = b->entry_road_reach;
    d->exit_road_reach = b->exit_road_reach;
    d->camera_x = b->camera_x;
    d->camera_y = b->camera_y;
    memcpy(d->bounds, b->frame_bounds, sizeof(d->bounds));
    d->framed = b->framing_ok;
    d->mesh_hash = b->scene_mesh_hash;
    d->fallback = fallback;
    d->psf_failure = psf_failure;
    d->command_count = s->display.count;
    ++d->builds;
    s->input = normalized;
    s->input.map = NULL;
    s->view = *view;
    s->ready = true;
    return 1;
}

const route_path_t *cr_scene_route(const cr_scene_t *s) {
    return s && s->ready ? &s->route : NULL;
}
const cr_scene_info_t *cr_scene_info(const cr_scene_t *s) {
    return s ? &s->info : NULL;
}

void cr_scene_paint(cr_scene_t *s, float tx, float ty, float c, float sn) {
    if (!s || !s->ready)
        return;
    const cr_scene_info_t *d = &s->info;
    render_push_mask_transform(tx - c * d->camera_x + sn * d->camera_y,
                               ty - sn * d->camera_x - c * d->camera_y, c, sn);
    render_set_mask_entry_fade(CR_SCENE_ENTRY_END, CR_SCENE_ENTRY_FADE);
    float xy[2 * 1200], color[4] = {0, 0, 0, 0};
    unsigned vertices = 0;
    for (unsigned i = 0; i <= s->display.count; ++i) {
        const cr_scene_command_t *command = i < s->display.count ? &s->display.commands[i] : NULL;
        bool triangle = command && command->op == CR_SCENE_TRIANGLE;
        if (vertices && (!triangle || vertices + 3 > 1200 || memcmp(color, command->v + 6, sizeof(color)))) {
            render_stock_road_triangles(xy, vertices, color);
            vertices = 0;
        }
        if (!command) {
            break;
        }
        const float *v = command->v;
        if (triangle) {
            memcpy(xy + 2 * vertices, v, 6 * sizeof(float));
            vertices += 3;
            memcpy(color, v + 6, sizeof(color));
            continue;
        }
        switch (command->op) {
        case CR_SCENE_DIRECTION_FADE:
            render_set_mask_direction_fade(v[0], v[1], v[2], v[3], v[4]);
            break;
        case CR_SCENE_BEGIN_OUTLINE:
            render_begin_outline_mask();
            break;
        case CR_SCENE_END_MASK:
            render_end_outline_mask();
            break;
        case CR_SCENE_TRIANGLE:
            break;
        }
    }
    render_pop_mask_transform();
    render_set_mask_entry_fade(0, 0);
    ++s->info.paint_count;
}

int cr_scene_road_style(const cr_scene_t *s, uint64_t route, uint64_t maneuver, cr_stock_road_style_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!s || !s->ready || s->input.route_generation != route || s->input.maneuver_generation != maneuver) {
        return 0;
    }
    *out = s->input.road_style;
    return 1;
}
