#include "stock_exit_scene.h"
#include <math.h>
#include <string.h>
static int scalar(const cr_stock_kdk_t *doc, const char *name, float *out) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!e || e->type != CR_STOCK_SIZE || e->count != 1 || !isfinite(e->numbers[0])) {
        return 0;
    }
    *out = e->numbers[0];
    return 1;
}
static int route_part(cr_stock_kdk_path_t *out, const cr_stock_exit_curve_t *curve, unsigned depth,
                      float tolerance) {
    cr_stock_kdk_path_t path;
    int sampled = tolerance ? cr_stock_exit_curve_sample(curve, tolerance, &path)
                            : cr_stock_exit_curve_native_sample(curve, depth, &path);
    if (!sampled) {
        return 0;
    }
    size_t first = 0;
    if (tolerance && out->count) {
        cr_stock_kdk_point_t last = out->points[out->count - 1], start = path.points[0];
        if (hypotf(last.x - start.x, last.y - start.y) > tolerance) {
            return 0;
        }
        first = 1;
    }
    size_t count = path.count - first;
    if (count > CR_STOCK_KDK_MAX_POINTS - out->count) {
        return 0;
    }
    memcpy(out->points + out->count, path.points + first, count * sizeof(path.points[0]));
    out->count += count;
    return 1;
}
static float stage_position(unsigned stage, float entrance, float outgoing) {
    /* Actual native prepared-row query 137A724. */
    return stage <= CR_EXIT_LAST_ENTRANCE_STAGE ? entrance : outgoing;
}
static int build_route(const cr_stock_exit_axis_segment_t *sources, float entrance, float outgoing,
                       float branch_offset, float length, float head, float tolerance,
                       cr_stock_exit_route_t *out) {
    memset(out, 0, sizeof(*out));
    for (unsigned i = 0; i < CR_EXIT_SINGLE_SOURCES; ++i) {
        cr_stock_exit_curve_t curve;
        float offset = i < 3 ? 0 : branch_offset;
        if (!cr_stock_exit_curve_offset(
                &sources[i].curve,
                stage_position(sources[i].stage_begin, entrance, outgoing) - offset,
                stage_position(sources[i].stage_end, entrance, outgoing) - offset, &curve)) {
            return 0;
        }
        if (i < 3) {
            if (!route_part(&out->body, &curve, sources[i].depth, tolerance)) {
                return 0;
            }
            continue;
        }
        if (length >= sources[i].nominal_length) {
            if (!route_part(&out->body, &curve, sources[i].depth, tolerance)) {
                return 0;
            }
            length -= sources[i].nominal_length;
        } else {
            cr_stock_exit_curve_arrow_t cut;
            if (!cr_stock_exit_curve_arrow_cut(&curve, sources[i].depth, sources[i].nominal_length,
                                               length, head, &cut) ||
                !route_part(&out->body, &cut.shaft, sources[i].depth, tolerance)) {
                return 0;
            }
            out->tip = cut.head.p[3];
            return 1;
        }
    }
    return 0;
}
static int surfaces(const cr_stock_exit_axis_segment_t *sources, unsigned first_source,
                    unsigned source_count, unsigned lanes, float pitch, float lane, float border,
                    const float pattern[CR_EXIT_TEXTURES], float entrance, float outgoing,
                    cr_stock_exit_single_scene_t *out) {
    for (unsigned s = first_source; s < first_source + source_count; ++s) {
        for (unsigned texture = 0; texture < CR_EXIT_TEXTURES; ++texture) {
            unsigned bands = texture == CR_EXIT_ROAD   ? lanes
                             : texture == CR_EXIT_DASH ? lanes - 1
                                                       : 2;
            if (!bands) {
                continue;
            }
            if (out->surface_count == CR_EXIT_FAN_BATCHES) {
                return 0;
            }
            cr_stock_exit_surface_t *b = &out->surfaces[out->surface_count];
            b->source = s;
            b->texture = texture;
            for (unsigned i = 0; i < bands; ++i) {
                float lower, upper;
                if (texture == CR_EXIT_ROAD) {
                    upper = (lanes - 1 - i) * pitch + lane * .5f;
                    lower = upper - lane;
                } else if (texture == CR_EXIT_DASH) {
                    upper = (lanes - 1 - i) * pitch - lane * .5f;
                    lower = upper - 2 * border;
                } else if (!i) {
                    lower = (lanes - 1) * pitch + lane * .5f;
                    upper = lower + border;
                } else {
                    upper = -lane * .5f;
                    lower = upper - border;
                }
                cr_stock_exit_strip_t strip;
                float begin = stage_position(sources[s].stage_begin, entrance, outgoing);
                float end = stage_position(sources[s].stage_end, entrance, outgoing);
                if (!cr_stock_exit_strip_compile(&sources[s].curve, sources[s].depth, lower + begin,
                                                 lower + end, upper + begin, upper + end,
                                                 pattern[texture], &strip)) {
                    return 0;
                }
                /* The left border reverses transverse texture orientation. */
                if (texture == CR_EXIT_BORDER && i == 1) {
                    for (unsigned v = 0; v < 2 * strip.count; ++v) {
                        strip.uv[v][0] = 1 - strip.uv[v][0];
                    }
                }
                unsigned vertices = 2 * strip.count;
                unsigned base = b->mesh.vertex_count;
                if (vertices > CR_EXIT_SINGLE_SURFACE_VERTICES - base ||
                    strip.index_count > CR_EXIT_SINGLE_SURFACE_INDICES - b->mesh.index_count) {
                    return 0;
                }
                memcpy(b->mesh.positions + base, strip.positions,
                       vertices * sizeof(strip.positions[0]));
                memcpy(b->mesh.uv + base, strip.uv, vertices * sizeof(strip.uv[0]));
                for (unsigned j = 0; j < strip.index_count; ++j) {
                    b->mesh.indices[b->mesh.index_count + j] =
                        (unsigned short)(base + strip.indices[j]);
                }
                b->mesh.vertex_count += vertices;
                b->mesh.index_count += strip.index_count;
            }
            ++out->surface_count;
        }
    }
    return 1;
}
typedef struct {
    unsigned kind;
    float lower[2], upper[2];
} lane_band_t;
/* Native 136D67C appends successive width decrements. A taper includes its
 * own shrinking/growing gap; the ordinary type7 boundary resumes outside it. */
static void lane_band(lane_band_t *bands, unsigned *count, unsigned kind, float begin, float end,
                      float edge[2]) {
    lane_band_t *b = &bands[(*count)++];
    b->kind = kind;
    b->upper[0] = edge[0];
    b->upper[1] = edge[1];
    edge[0] -= begin;
    edge[1] -= end;
    b->lower[0] = edge[0];
    b->lower[1] = edge[1];
}
static int lane_mesh_append(cr_stock_exit_surface_mesh_t *mesh,
                            const cr_stock_exit_strip_t *strip) {
    unsigned vertices = 2 * strip->count, base = mesh->vertex_count;
    if (vertices > CR_EXIT_LAYOUT_SURFACE_VERTICES - base ||
        strip->index_count > CR_EXIT_LAYOUT_SURFACE_INDICES - mesh->index_count) {
        return 0;
    }
    memcpy(mesh->positions + base, strip->positions, vertices * sizeof(strip->positions[0]));
    memcpy(mesh->uv + base, strip->uv, vertices * sizeof(strip->uv[0]));
    for (unsigned j = 0; j < strip->index_count; ++j) {
        mesh->indices[mesh->index_count + j] = (unsigned short)(base + strip->indices[j]);
    }
    mesh->vertex_count += vertices;
    mesh->index_count += strip->index_count;
    return 1;
}
static unsigned row_width(const cp_exit_lane_layout_t *layout, unsigned row, unsigned stage) {
    return stage <= CR_EXIT_LAST_ENTRANCE_STAGE ? layout->entrance_width[row]
                                                : layout->outgoing_width[row];
}
static int layout_surfaces(const cr_stock_exit_axis_segment_t *sources, unsigned first_source,
                           unsigned source_count, const cp_exit_lane_layout_t *layout, float pitch,
                           float lane, float border, const float pattern[CR_EXIT_TEXTURES],
                           cr_stock_exit_single_scene_t *out) {
    static const unsigned kinds[] = {CR_EXIT_BAND_LANE,
                                     CR_EXIT_BAND_GROW_LANE_FIRST,
                                     CR_EXIT_BAND_SHRINK_LANE_FIRST,
                                     CR_EXIT_BAND_GROW_GAP_FIRST,
                                     CR_EXIT_BAND_SHRINK_GAP_FIRST,
                                     CR_EXIT_BAND_TAPER_GAP,
                                     CR_EXIT_BAND_DASH};
    unsigned taper = layout->entrance_width[0] || layout->outgoing_width[0] ? 0 : layout->count - 1;
    int opening = !!layout->entrance_width[taper];
    for (unsigned s = first_source; s < first_source + source_count; ++s) {
        const cr_stock_exit_axis_segment_t *source = &sources[s];
        lane_band_t bands[2 * CR_LANE_CAPACITY + 1];
        unsigned count = 0, index = s - first_source, n = layout->count;
        float edge[2] = {
            stage_position(source->stage_begin, layout->entrance[n - 1], layout->outgoing[n - 1]) *
                    pitch +
                lane * .5f,
            stage_position(source->stage_end, layout->entrance[n - 1], layout->outgoing[n - 1]) *
                    pitch +
                lane * .5f};
        float initial[2] = {edge[0], edge[1]};
        for (unsigned row = n; row-- > 0;) {
            unsigned start = row_width(layout, row, source->stage_begin);
            unsigned end = row_width(layout, row, source->stage_end);
            if (!start && !end) {
                lane_band(bands, &count, CR_EXIT_BAND_LANE, lane, lane, edge);
            } else if (start && !end) {
                if (index == CR_EXIT_LAST_ENTRANCE_STAGE) {
                    if (start == CP_EXIT_WIDTH_GAP_THEN_LANE) {
                        lane_band(bands, &count, CR_EXIT_BAND_TAPER_GAP, 0, 2 * border, edge);
                    }
                    lane_band(bands, &count,
                              start == CP_EXIT_WIDTH_LANE_THEN_GAP ? CR_EXIT_BAND_GROW_LANE_FIRST
                                                                   : CR_EXIT_BAND_GROW_GAP_FIRST,
                              0, lane, edge);
                    if (start == CP_EXIT_WIDTH_LANE_THEN_GAP) {
                        lane_band(bands, &count, CR_EXIT_BAND_TAPER_GAP, 0, 2 * border, edge);
                    }
                } else if (index > CR_EXIT_LAST_ENTRANCE_STAGE) {
                    lane_band(bands, &count, CR_EXIT_BAND_LANE, lane, lane, edge);
                }
            } else if (!start && end) {
                if (index < CR_EXIT_LAST_ENTRANCE_STAGE) {
                    lane_band(bands, &count, CR_EXIT_BAND_LANE, lane, lane, edge);
                } else if (index == CR_EXIT_LAST_ENTRANCE_STAGE) {
                    if (end == CP_EXIT_WIDTH_GAP_THEN_LANE) {
                        lane_band(bands, &count, CR_EXIT_BAND_TAPER_GAP, 2 * border, 0, edge);
                    }
                    lane_band(bands, &count,
                              end == CP_EXIT_WIDTH_LANE_THEN_GAP ? CR_EXIT_BAND_SHRINK_LANE_FIRST
                                                                 : CR_EXIT_BAND_SHRINK_GAP_FIRST,
                              lane, 0, edge);
                    if (end == CP_EXIT_WIDTH_LANE_THEN_GAP) {
                        lane_band(bands, &count, CR_EXIT_BAND_TAPER_GAP, 2 * border, 0, edge);
                    }
                }
            }
            if (row) {
                int adjacent_taper = row == taper || row - 1 == taper;
                int complete_boundary = !adjacent_taper || (opening ? source->stage_begin >= 2
                                                                    : source->stage_end <= 1);
                if (complete_boundary) {
                    lane_band(bands, &count, CR_EXIT_BAND_DASH, 2 * border, 2 * border, edge);
                }
            }
        }
        for (unsigned texture = 0; texture < CR_EXIT_TEXTURES; ++texture) {
            if (out->surface_count == CR_EXIT_FAN_BATCHES) {
                return 0;
            }
            cr_stock_exit_surface_t *surface = &out->surfaces[out->surface_count];
            surface->source = s;
            surface->texture = texture;
            if (texture != CR_EXIT_BORDER) {
                for (unsigned k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
                    if ((texture == CR_EXIT_DASH) != (kinds[k] == CR_EXIT_BAND_DASH)) {
                        continue;
                    }
                    for (unsigned b = 0; b < count; ++b) {
                        if (bands[b].kind != kinds[k]) {
                            continue;
                        }
                        cr_stock_exit_strip_t strip;
                        if (!cr_stock_exit_strip_band(&source->curve, source->depth,
                                                      bands[b].lower[0], bands[b].lower[1],
                                                      bands[b].upper[0], bands[b].upper[1],
                                                      pattern[texture], kinds[k], lane, &strip) ||
                            !lane_mesh_append(&surface->mesh, &strip)) {
                            return 0;
                        }
                    }
                }
            } else {
                for (unsigned side = 0; side < 2; ++side) {
                    float lower[2], upper[2];
                    for (unsigned e = 0; e < 2; ++e) {
                        lower[e] = side ? edge[e] - border : initial[e];
                        upper[e] = lower[e] + border;
                    }
                    cr_stock_exit_strip_t strip;
                    if (!cr_stock_exit_strip_compile(&source->curve, source->depth, lower[0],
                                                     lower[1], upper[0], upper[1], pattern[texture],
                                                     &strip)) {
                        return 0;
                    }
                    if (side) {
                        for (unsigned v = 0; v < 2 * strip.count; ++v) {
                            strip.uv[v][0] = 1 - strip.uv[v][0];
                        }
                    }
                    if (!lane_mesh_append(&surface->mesh, &strip)) {
                        return 0;
                    }
                }
            }
            if (surface->mesh.vertex_count) {
                ++out->surface_count;
            } else {
                memset(surface, 0, sizeof(*surface));
            }
        }
    }
    return 1;
}

int cr_stock_exit_single_compile(const cr_stock_kdk_t *doc, unsigned direction, unsigned lanes,
                                 unsigned recommended, unsigned width, unsigned height,
                                 cr_stock_exit_single_scene_t *out) {
    const cp_exit_lane_group_t group = {lanes, recommended, 0, 0};
    return cr_stock_exit_single_group_compile(doc, direction, &group, width, height, out);
}
int cr_stock_exit_single_group_compile(const cr_stock_kdk_t *doc, unsigned direction,
                                       const cp_exit_lane_group_t *group, unsigned width,
                                       unsigned height, cr_stock_exit_single_scene_t *out) {
    cp_exit_lane_fan_t fan = {0};
    if (!group || group->count > CR_LANE_CAPACITY) {
        if (out) {
            memset(out, 0, sizeof(*out));
        }
        return 0;
    }
    fan.count = group->count;
    fan.recommended = group->recommended;
    fan.entrance_origin = group->entrance_origin;
    fan.outgoing_origin = group->outgoing_origin;
    for (unsigned i = 0; i < fan.count; ++i) {
        fan.directions[i] = direction;
    }
    return cr_stock_exit_fan_compile(doc, &fan, width, height, out);
}
/* Fit the same bounded cubic inputs used by the ExitView meshes to cropped
 * PSF polylines. A single scale puts the fork at the stock camera's nominal
 * distance. All branch angles and relative lengths stay in that same frame. */
typedef struct {
    const cr_stock_kdk_path_t *axis;
    float length_at[CR_STOCK_KDK_MAX_POINTS];
    float length;
} exit_psf_axis_t;

static int psf_axis(const cr_stock_kdk_path_t *path, exit_psf_axis_t *out) {
    if (path->count < 2 || path->count > CR_STOCK_KDK_MAX_POINTS || path->points[0].x ||
        path->points[0].y || path->points[0].z) {
        return 0;
    }
    out->axis = path;
    out->length_at[0] = 0;
    for (size_t i = 1; i < path->count; ++i) {
        cr_stock_kdk_point_t a = path->points[i - 1], b = path->points[i];
        float length = hypotf(b.x - a.x, b.y - a.y);
        out->length_at[i] = out->length_at[i - 1] + length;
        if (!isfinite(out->length_at[i]) || out->length_at[i] <= out->length_at[i - 1] || b.z) {
            return 0;
        }
    }
    out->length = out->length_at[path->count - 1];
    return 1;
}

static cr_stock_kdk_point_t psf_point(const exit_psf_axis_t *axis, float distance) {
    size_t i = 1;
    while (i + 1 < axis->axis->count && axis->length_at[i] < distance) {
        ++i;
    }
    float t = (distance - axis->length_at[i - 1]) / (axis->length_at[i] - axis->length_at[i - 1]);
    cr_stock_kdk_point_t a = axis->axis->points[i - 1], b = axis->axis->points[i];
    return (cr_stock_kdk_point_t){a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), 0};
}

static int psf_control(const exit_psf_axis_t *axis, float at, float probe, float arm,
                       cr_stock_kdk_point_t *control) {
    cr_stock_kdk_point_t a = psf_point(axis, fmaxf(0, at - probe)),
                         b = psf_point(axis, fminf(axis->length, at + probe));
    float dx = b.x - a.x, dy = b.y - a.y, length = hypotf(dx, dy);
    if (length <= 0) {
        return 0;
    }
    cr_stock_kdk_point_t p = psf_point(axis, at);
    *control = (cr_stock_kdk_point_t){p.x + arm * dx / length, p.y + arm * dy / length, 0};
    return 1;
}

static int psf_fit(const cr_stock_exit_curve_t *curve, cr_stock_kdk_point_t reference, float t,
                   float join, float tolerance) {
    float u = 1 - t;
    float a = u * u * u, b = 3 * t * u * u, c = 3 * t * t * u, d = t * t * t;
    float x = a * curve->p[0].x + b * curve->p[1].x + c * curve->p[2].x + d * curve->p[3].x;
    float y = a * curve->p[0].y + b * curve->p[1].y + c * curve->p[2].y + d * curve->p[3].y;
    return hypotf(x - (reference.x + (a + b) * join), y - reference.y) <= tolerance;
}

static int psf_segment(const exit_psf_axis_t *axis, float from, float to,
                       cr_stock_kdk_point_t origin, float scale, float lane, float join,
                       cr_stock_exit_axis_segment_t *segment) {
    float length = fabsf(to - from), probe = lane / (4 * scale);
    if (length <= 0) {
        return 0;
    }
    float arm = (to - from) / 3;
    cr_stock_exit_curve_t *curve = &segment->curve;
    curve->p[0] = psf_point(axis, from);
    curve->p[3] = psf_point(axis, to);
    if (!psf_control(axis, to, probe, from == 0 ? -length * .25f : -arm, &curve->p[2])) {
        return 0;
    }
    if (from == 0) {
        /* Anchor the outgoing group to its physical entrance lanes and blend
         * toward the surveyed axis by the end of the first curve. */
        curve->p[0].x += join;
        curve->p[1] = (cr_stock_kdk_point_t){join, length * .4f, 0};
    } else if (!psf_control(axis, from, probe, arm, &curve->p[1])) {
        return 0;
    }
    enum { FIT_CHECK_STEPS = 8 };
    float tolerance = lane / (2 * scale);
    for (unsigned i = 1; i < FIT_CHECK_STEPS; ++i) {
        float t = (float)i / FIT_CHECK_STEPS;
        if (!psf_fit(curve, psf_point(axis, from + t * (to - from)), t, join, tolerance)) {
            return 0;
        }
    }
    for (size_t i = 1; i + 1 < axis->axis->count; ++i) {
        float t = (axis->length_at[i] - from) / (to - from);
        if (t > 0 && t < 1 && !psf_fit(curve, axis->axis->points[i], t, join, tolerance)) {
            return 0;
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        curve->p[i].x = (curve->p[i].x - origin.x) * scale;
        curve->p[i].y = (curve->p[i].y - origin.y) * scale;
    }
    segment->depth = CR_EXIT_CURVE_BEND_DEPTH;
    segment->nominal_length = length * scale;
    return 1;
}

static int psf_fork(const cr_stock_psf_scene_t *map, const cp_exit_lane_fan_t *fan,
                    unsigned branches, const unsigned *directions, const unsigned *counts,
                    const float *angles, const float lengths[3], float lane,
                    const float branch_offsets[CP_EXIT_BRANCH_CAPACITY],
                    cr_stock_exit_axis_segment_t sources[CR_EXIT_FAN_SOURCES]) {
    enum {
        FORK_MIN_LANES = 2,
        FORK_MAX_LANES = 3,
        FORK_BRANCHES = 2,
        FORK_ROADS = 1 + FORK_BRANCHES,
        DEDICATED_THROUGH_LANES = 2
    };
    if (!map->key || map->count != FORK_ROADS || map->entrance >= map->count ||
        map->exit >= map->count || map->entrance == map->exit || fan->count < FORK_MIN_LANES ||
        fan->count > FORK_MAX_LANES || branches != FORK_BRANCHES ||
        map->roads[map->entrance].lane_count != fan->count) {
        return 0;
    }
    if (fan->count == FORK_MAX_LANES) {
        /* Three approach lanes are the dedicated 2+1 case. A second
         * membership would require verifying shared-lane connectivity. */
        unsigned through = directions[0] == CP_EXIT_DIRECTION_STRAIGHT ? 0 : 1;
        if (counts[through] != DEDICATED_THROUGH_LANES || counts[0] + counts[1] != fan->count) {
            return 0;
        }
    }
    size_t other = 0;
    while (other == map->entrance || other == map->exit) {
        ++other;
    }
    exit_psf_axis_t entry;
    if (!psf_axis(&map->roads[map->entrance].axis, &entry)) {
        return 0;
    }
    float scale = (lengths[0] + lengths[1] + lengths[2]) / entry.length;
    if (!isfinite(scale) || scale <= 0) {
        return 0;
    }
    cr_stock_kdk_point_t origin = psf_point(&entry, entry.length);
    float start = entry.length;
    for (unsigned i = 0; i < 3; ++i) {
        float end = i == 2 ? 0 : start - lengths[i] / scale;
        if (!psf_segment(&entry, start, end, origin, scale, lane, 0, &sources[i])) {
            return 0;
        }
        sources[i].stage_begin = i;
        sources[i].stage_end = i + 1;
        start = end;
    }
    for (unsigned b = 0; b < branches; ++b) {
        size_t road = directions[b] == fan->selected ? map->exit : other;
        exit_psf_axis_t axis;
        if (map->roads[road].lane_count != counts[b] || !psf_axis(&map->roads[road].axis, &axis)) {
            return 0;
        }
        cr_stock_kdk_point_t p = axis.axis->points[1];
        const float radians_to_degrees = 57.29577951308232f;
        float bearing = atan2f(p.x, p.y) * radians_to_degrees;
        float expected = angles[b] > 180 ? angles[b] - 360 : angles[b];
        if (fabsf(bearing - expected) > CR_MAP_CONTINUATION_TOLERANCE_DEG) {
            return 0;
        }
        float middle = axis.length * .8f;
        for (unsigned i = 0; i < 2; ++i) {
            cr_stock_exit_axis_segment_t *segment = &sources[3 + 2 * b + i];
            if (!psf_segment(&axis, i ? middle : 0, i ? axis.length : middle, origin, scale, lane,
                             i ? 0 : branch_offsets[b] / scale, segment)) {
                return 0;
            }
            segment->stage_begin = 3;
            segment->stage_end = 4;
        }
    }
    return 1;
}

static int scene_compile(const cr_stock_kdk_t *doc, const cp_exit_lane_fan_t *fan,
                         const cp_exit_lane_layout_t *layout, const cr_stock_psf_scene_t *map,
                         unsigned width, unsigned height, cr_stock_exit_single_scene_t *out) {
    cr_stock_exit_axis_segment_t sources[CR_EXIT_FAN_SOURCES] = {0};
    cr_stock_exit_axis_segment_t route_sources[CR_EXIT_SINGLE_SOURCES];
    unsigned branches = 0, begin[CP_EXIT_BRANCH_CAPACITY], counts[CP_EXIT_BRANCH_CAPACITY] = {0},
             directions[CP_EXIT_BRANCH_CAPACITY];
    float angles[CP_EXIT_BRANCH_CAPACITY], branch_offsets[CP_EXIT_BRANCH_CAPACITY] = {0};
    cr_stock_exit_axis_t branch;
    cr_stock_specular_properties_t specular;
    float parent[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float lengths[3], lane, border, pattern[CR_EXIT_TEXTURES], arrow, head, shaft, head_width,
        arrow_height, bevel, all[CR_LANE_CAPACITY], preferred[CR_LANE_CAPACITY],
        camera_all[CR_LANE_CAPACITY], center;
    cr_stock_exitview_metrics_t metrics;
    unsigned n = 0, camera_count = 0;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!fan || !isfinite(fan->entrance_origin) || !isfinite(fan->outgoing_origin)) {
        return 0;
    }
    unsigned lanes = fan->count, recommended = fan->recommended;
    if (!lanes || lanes > CR_LANE_CAPACITY || !recommended || recommended >> lanes ||
        !cr_stock_exitview_metrics(doc, &metrics) || !scalar(doc, "EntranceLength", &lengths[0]) ||
        !scalar(doc, "Shoulder1Length", &lengths[1]) || !scalar(doc, "Ramp1Length", &lengths[2]) ||
        !scalar(doc, "LaneWidth", &lane) || !scalar(doc, "BorderMarkingWidth", &border) ||
        !scalar(doc, "RoadPatternLength", &pattern[CR_EXIT_ROAD]) ||
        !scalar(doc, "BetweenMarkingPatternLength", &pattern[CR_EXIT_DASH]) ||
        !scalar(doc, "BorderMarkingPatternLength", &pattern[CR_EXIT_BORDER]) ||
        !scalar(doc, "ArrowLength", &arrow) || !scalar(doc, "ArrowHeadLength", &head) ||
        !scalar(doc, "ArrowLineWidth", &shaft) || !scalar(doc, "ArrowHeadWidth", &head_width) ||
        !scalar(doc, "ArrowHeight", &arrow_height) || !scalar(doc, "ArrowBevelRadius", &bevel) ||
        !scalar(doc, "FogStart", &out->road.fog_start) ||
        !scalar(doc, "FogEnd", &out->road.fog_end) ||
        !cr_stock_specular_properties_from_kdk(doc, &specular)) {
        goto fail;
    }
    unsigned branch_mask = cp_exit_fan_branches(fan);
    if (!branch_mask) {
        goto fail;
    }
    for (unsigned d = 1; d < CP_EXIT_DIRECTION_COUNT; ++d) {
        if (!(branch_mask & (1u << d))) {
            continue;
        }
        if (branches == CP_EXIT_BRANCH_CAPACITY ||
            !cr_stock_exit_direction_angle(doc, d, &angles[branches])) {
            goto fail;
        }
        directions[branches] = d;
        begin[branches] = lanes;
        for (unsigned i = 0; i < lanes; ++i) {
            if (fan->directions[i] != d && fan->secondary[i] != d) {
                continue;
            }
            if (begin[branches] == lanes) {
                begin[branches] = i;
            }
            ++counts[branches];
        }
        if (map) {
            branch_offsets[branches] =
                (fan->outgoing_origin + begin[branches] + (counts[branches] - 1) * .5f) *
                metrics.pitch;
        }
        ++branches;
    }
    memcpy(out->road.light_direction, specular.light_direction, sizeof(out->road.light_direction));
    if (map) {
        if (!(branch_mask & (1u << CP_EXIT_DIRECTION_STRAIGHT)) || !fan->selected ||
            fan->selected >= CP_EXIT_DIRECTION_COUNT || !(branch_mask & (1u << fan->selected)) ||
            !psf_fork(map, fan, branches, directions, counts, angles, lengths, lane, branch_offsets,
                      sources)) {
            goto fail;
        }
    } else {
        float start = 0;
        for (unsigned i = 0; i < 3; ++i) {
            if (!cr_stock_exit_curve_build(start, lengths[i], 0, 0, parent, &sources[i].curve)) {
                goto fail;
            }
            sources[i].stage_begin = i;
            sources[i].stage_end = i + 1;
            sources[i].nominal_length = lengths[i];
            sources[i].depth = i == 1 ? CR_EXIT_CURVE_BEND_DEPTH : CR_EXIT_CURVE_STRAIGHT_DEPTH;
            start += lengths[i];
        }
        if (!cr_stock_exit_curve_end_frame(&sources[2].curve, parent)) {
            goto fail;
        }
        for (unsigned b = 0; b < branches; ++b) {
            if (!cr_stock_exit_axis_single(doc, angles[b], parent, &branch)) {
                goto fail;
            }
            memcpy(sources + 3 + 2 * b, branch.segments, 2 * sizeof(sources[0]));
        }
    }
    for (unsigned i = 0; i < lanes; ++i) {
        all[i] = (layout ? layout->entrance[i] : fan->entrance_origin + i) * metrics.pitch;
        if (!camera_count || camera_all[camera_count - 1] != all[i]) {
            camera_all[camera_count++] = all[i];
        }
        if ((recommended & (1u << i)) && (!n || preferred[n - 1] != all[i])) {
            preferred[n++] = all[i];
        }
    }
    if (!cr_stock_exitview_center(preferred, n, camera_all, camera_count, metrics.half_width,
                                  &center) ||
        !cr_stock_exitview_camera(doc, center, width, height, &out->camera)) {
        goto fail;
    }
    if (layout ? !layout_surfaces(sources, 0, 3, layout, metrics.pitch, lane, border, pattern, out)
               : !surfaces(sources, 0, 3, lanes, metrics.pitch, lane, border, pattern,
                           fan->entrance_origin * metrics.pitch,
                           fan->outgoing_origin * metrics.pitch, out)) {
        goto fail;
    }
    for (unsigned b = 0; b < branches; ++b) {
        if (layout
                ? !layout_surfaces(sources, 3 + 2 * b, 2, layout, metrics.pitch, lane, border,
                                   pattern, out)
                : !surfaces(sources, 3 + 2 * b, 2, counts[b], metrics.pitch, lane, border, pattern,
                            (fan->entrance_origin + begin[b]) * metrics.pitch - branch_offsets[b],
                            (fan->outgoing_origin + begin[b]) * metrics.pitch - branch_offsets[b],
                            out)) {
            goto fail;
        }
    }
    memcpy(route_sources, sources, 3 * sizeof(sources[0]));
    unsigned arrows = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < lanes; ++i) {
            unsigned d = pass ? fan->secondary[i] : fan->directions[i];
            if (!d) {
                continue;
            }
            unsigned owner = 0;
            while (owner < branches && directions[owner] != d) {
                ++owner;
            }
            if (owner == branches || arrows == CR_EXIT_FAN_ARROWS) {
                goto fail;
            }
            memcpy(route_sources + 3, sources + 3 + 2 * owner, 2 * sizeof(sources[0]));
            float shaft_length = arrow, head_length = head;
            if (map) {
                /* Leave room for the tip on the cropped branch, including
                 * when the map provides only a short ramp. */
                float reach = route_sources[3].nominal_length + route_sources[4].nominal_length;
                shaft_length = fmaxf(shaft_length, reach * .55f);
                head_length = fminf(head_length, reach * .25f);
            }
            int on_route = (recommended & (1u << i)) && (!fan->selected || fan->selected == d);
            const cr_stock_kdk_entry_t *color = cr_stock_kdk_find(
                doc, on_route ? "RecommendedArrowFillColor" : "PossibleArrowFillColor");
            if (!color || color->type != CR_STOCK_COLOR || color->count != 1) {
                goto fail;
            }
            /* P5092 gives both arrow roles the same blue. Use the existing
             * lane panel's gray for possible arrows in the PSF view. */
            enum { EXIT_POSSIBLE_LANE_RGB = 0x999999 };
            uint32_t fill = map && !on_route ? EXIT_POSSIBLE_LANE_RGB : color->colors[0];
            if (!build_route(route_sources, all[i],
                             (layout ? layout->outgoing[i] : fan->outgoing_origin + i) *
                                 metrics.pitch,
                             branch_offsets[owner], shaft_length, head_length, map ? shaft / 16 : 0,
                             &out->routes[arrows]) ||
                !cr_stock_arrow_from_parameters(&out->routes[arrows].body, &out->routes[arrows].tip,
                                                shaft, head_width, arrow_height, bevel, fill,
                                                &out->arrows[arrows])) {
                goto fail;
            }
            unsigned char bgr[3] = {(unsigned char)fill, (unsigned char)(fill >> 8),
                                    (unsigned char)(fill >> 16)};
            if (!cr_stock_specular_prepare(&specular, out->camera.view, out->camera.normal,
                                           out->camera.view_projection, bgr,
                                           &out->uniforms[arrows])) {
                goto fail;
            }
            if (map && on_route) {
                out->recommended_arrows |= 1u << arrows;
            }
            ++arrows;
        }
    }
    out->count = arrows;
    return 1;
fail:
    out->count = out->surface_count = out->recommended_arrows = 0;
    return 0;
}

int cr_stock_exit_fan_compile(const cr_stock_kdk_t *doc, const cp_exit_lane_fan_t *fan,
                              unsigned width, unsigned height, cr_stock_exit_single_scene_t *out) {
    return scene_compile(doc, fan, NULL, NULL, width, height, out);
}
int cr_stock_exit_psf_compile(const cr_stock_kdk_t *doc, const cp_exit_lane_fan_t *fan,
                              const cr_stock_psf_scene_t *map, unsigned width, unsigned height,
                              cr_stock_exit_single_scene_t *out) {
    if (!fan || !map || fan->entrance_origin != fan->outgoing_origin) {
        if (out) {
            out->count = out->surface_count = out->recommended_arrows = 0;
        }
        return 0;
    }
    cp_exit_lane_fan_t centered = *fan;
    float half_span = (centered.count - 1.f) * .5f;
    centered.entrance_origin -= half_span;
    centered.outgoing_origin -= half_span;
    return scene_compile(doc, &centered, NULL, map, width, height, out);
}
int cr_stock_exit_lane_layout_compile(const cr_stock_kdk_t *doc,
                                      const cp_exit_lane_layout_t *layout, unsigned width,
                                      unsigned height, cr_stock_exit_single_scene_t *out) {
    cp_exit_lane_fan_t fan = {0};
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!out || !layout || layout->count < 2 || layout->count > CR_LANE_CAPACITY) {
        return 0;
    }
    unsigned changed = 0, edge = 0;
    for (unsigned i = 0; i < layout->count; ++i) {
        unsigned a = layout->entrance_width[i], b = layout->outgoing_width[i];
        if (!isfinite(layout->entrance[i]) || !isfinite(layout->outgoing[i]) ||
            a > CP_EXIT_WIDTH_GAP_THEN_LANE || b > CP_EXIT_WIDTH_GAP_THEN_LANE || (a && b)) {
            return 0;
        }
        if (a || b) {
            ++changed;
            edge = i;
        }
    }
    if (changed != 1 || (edge && edge != layout->count - 1)) {
        return 0;
    }
    unsigned expected = edge ? CP_EXIT_WIDTH_LANE_THEN_GAP : CP_EXIT_WIDTH_GAP_THEN_LANE;
    if ((layout->entrance_width[edge] | layout->outgoing_width[edge]) != expected) {
        return 0;
    }
    unsigned neighbor = edge ? edge - 1 : 1;
    float entrance_base = layout->entrance[neighbor] - neighbor;
    float outgoing_base = layout->outgoing[neighbor] - neighbor;
    for (unsigned i = 0; i < layout->count; ++i) {
        float entrance = entrance_base + i, outgoing = outgoing_base + i;
        if (i == edge) {
            if (layout->entrance_width[i]) {
                entrance = entrance_base + neighbor;
            } else {
                outgoing = outgoing_base + neighbor;
            }
        }
        if (layout->entrance[i] != entrance || layout->outgoing[i] != outgoing) {
            return 0;
        }
        fan.directions[i] = layout->direction;
    }
    fan.count = layout->count;
    fan.recommended = layout->recommended;
    fan.selected = layout->direction;
    return scene_compile(doc, &fan, layout, NULL, width, height, out);
}
