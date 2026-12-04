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
static int route_part(cr_stock_kdk_path_t *out, const cr_stock_exit_curve_t *curve,
                      unsigned depth) {
    cr_stock_kdk_path_t path;
    if (!cr_stock_exit_curve_native_sample(curve, depth, &path) ||
        path.count > CR_STOCK_KDK_MAX_POINTS - out->count) {
        return 0;
    }
    memcpy(out->points + out->count, path.points, path.count * sizeof(path.points[0]));
    out->count += path.count;
    return 1;
}
static float stage_position(unsigned stage, float entrance, float outgoing) {
    /* Actual native prepared-row query 137A724. */
    return stage <= CR_EXIT_LAST_ENTRANCE_STAGE ? entrance : outgoing;
}
static int build_route(const cr_stock_exit_axis_segment_t *sources, float entrance, float outgoing,
                       float length, float head, cr_stock_exit_route_t *out) {
    memset(out, 0, sizeof(*out));
    for (unsigned i = 0; i < CR_EXIT_SINGLE_SOURCES; ++i) {
        cr_stock_exit_curve_t curve;
        if (!cr_stock_exit_curve_offset(
                &sources[i].curve, stage_position(sources[i].stage_begin, entrance, outgoing),
                stage_position(sources[i].stage_end, entrance, outgoing), &curve)) {
            return 0;
        }
        if (i < 3) {
            if (!route_part(&out->body, &curve, sources[i].depth)) {
                return 0;
            }
            continue;
        }
        if (length >= sources[i].nominal_length) {
            if (!route_part(&out->body, &curve, sources[i].depth)) {
                return 0;
            }
            length -= sources[i].nominal_length;
        } else {
            cr_stock_exit_curve_arrow_t cut;
            if (!cr_stock_exit_curve_arrow_cut(&curve, sources[i].depth, sources[i].nominal_length,
                                               length, head, &cut) ||
                !route_part(&out->body, &cut.shaft, sources[i].depth)) {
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
static int scene_compile(const cr_stock_kdk_t *doc, const cp_exit_lane_fan_t *fan,
                         const cp_exit_lane_layout_t *layout, unsigned width, unsigned height,
                         cr_stock_exit_single_scene_t *out) {
    cr_stock_exit_axis_segment_t sources[CR_EXIT_FAN_SOURCES] = {0};
    cr_stock_exit_axis_segment_t route_sources[CR_EXIT_SINGLE_SOURCES];
    unsigned branches = 0, begin[CP_EXIT_BRANCH_CAPACITY], counts[CP_EXIT_BRANCH_CAPACITY] = {0},
             directions[CP_EXIT_BRANCH_CAPACITY];
    float angles[CP_EXIT_BRANCH_CAPACITY];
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
        ++branches;
    }
    memcpy(out->road.light_direction, specular.light_direction, sizeof(out->road.light_direction));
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
        if (layout ? !layout_surfaces(sources, 3 + 2 * b, 2, layout, metrics.pitch, lane, border,
                                      pattern, out)
                   : !surfaces(sources, 3 + 2 * b, 2, counts[b], metrics.pitch, lane, border,
                               pattern, (fan->entrance_origin + begin[b]) * metrics.pitch,
                               (fan->outgoing_origin + begin[b]) * metrics.pitch, out)) {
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
            const cr_stock_kdk_entry_t *color = cr_stock_kdk_find(
                doc, (recommended & (1u << i)) && (!fan->selected || fan->selected == d)
                         ? "RecommendedArrowFillColor"
                         : "PossibleArrowFillColor");
            if (!color || color->type != CR_STOCK_COLOR || color->count != 1 ||
                !build_route(route_sources, all[i],
                             (layout ? layout->outgoing[i] : fan->outgoing_origin + i) *
                                 metrics.pitch,
                             arrow, head, &out->routes[arrows]) ||
                !cr_stock_arrow_from_parameters(&out->routes[arrows].body, &out->routes[arrows].tip,
                                                shaft, head_width, arrow_height, bevel,
                                                color->colors[0], &out->arrows[arrows])) {
                goto fail;
            }
            unsigned char bgr[3] = {(unsigned char)color->colors[0],
                                    (unsigned char)(color->colors[0] >> 8),
                                    (unsigned char)(color->colors[0] >> 16)};
            if (!cr_stock_specular_prepare(&specular, out->camera.view, out->camera.normal,
                                           out->camera.view_projection, bgr,
                                           &out->uniforms[arrows])) {
                goto fail;
            }
            ++arrows;
        }
    }
    out->count = arrows;
    return 1;
fail:
    out->count = out->surface_count = 0;
    return 0;
}

int cr_stock_exit_fan_compile(const cr_stock_kdk_t *doc, const cp_exit_lane_fan_t *fan,
                              unsigned width, unsigned height, cr_stock_exit_single_scene_t *out) {
    return scene_compile(doc, fan, NULL, width, height, out);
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
    return scene_compile(doc, &fan, layout, width, height, out);
}
