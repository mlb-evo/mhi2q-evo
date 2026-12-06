#include "stock_exit_road.h"
#include <math.h>
#include <string.h>
typedef struct {
    float lane, border, road, between, ramp, hov, border_pattern, guard, rails;
} road_config_t;
/* Sole embedded profile: the native config scale (+4) is its default. */
static const float scale = 1;
static int scalar(const cr_stock_kdk_t *doc, const char *name, float *out) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!e || e->type != CR_STOCK_SIZE || e->count != 1 || !isfinite(e->numbers[0]) ||
        e->numbers[0] <= 0) {
        return 0;
    }
    *out = e->numbers[0];
    return 1;
}
static int visibility(const cr_stock_kdk_t *doc, const char *name, float *out) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    if (!e || e->type != CR_STOCK_VISIBILITY || e->count != 1) {
        return 0;
    }
    *out = e->numbers[0];
    return 1;
}
static int config(const cr_stock_kdk_t *doc, road_config_t *out) {
    return scalar(doc, "LaneWidth", &out->lane) && scalar(doc, "GuardRailWidth", &out->guard) &&
           visibility(doc, "GuardRails", &out->rails) &&
           scalar(doc, "BorderMarkingWidth", &out->border) &&
           scalar(doc, "RoadPatternLength", &out->road) &&
           scalar(doc, "BetweenMarkingPatternLength", &out->between) &&
           scalar(doc, "RampMarkingPatternLength", &out->ramp) &&
           scalar(doc, "HOVLanePatternLength", &out->hov) &&
           scalar(doc, "BorderMarkingPatternLength", &out->border_pattern);
}
static int same(cr_stock_kdk_point_t a, cr_stock_kdk_point_t b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
/* EAEA5C: the start coincides with the end or a control point. */
static int degenerate(const cr_stock_exit_road_strip_t *s) {
    return same(s->curve.p[0], s->curve.p[3]) || same(s->curve.p[0], s->curve.p[1]) ||
           same(s->curve.p[0], s->curve.p[2]);
}
static int append(cr_stock_exit_road_mesh_t *mesh, const cr_stock_exit_strip_t *strip, int mirror) {
    unsigned vertices = 2 * strip->count, base = mesh->vertex_count;
    if (vertices > CR_EXIT_ROAD_MESH_VERTICES - base ||
        strip->index_count > CR_EXIT_ROAD_MESH_INDICES - mesh->index_count) {
        return 0;
    }
    memcpy(mesh->positions + base, strip->positions, vertices * sizeof(strip->positions[0]));
    memcpy(mesh->uv + base, strip->uv, vertices * sizeof(strip->uv[0]));
    if (mirror) {
        for (unsigned v = 0; v < vertices; ++v) {
            mesh->uv[base + v][0] = 1 - mesh->uv[base + v][0];
        }
    }
    for (unsigned j = 0; j < strip->index_count; ++j) {
        mesh->indices[mesh->index_count + j] = (unsigned short)(base + strip->indices[j]);
    }
    mesh->vertex_count += vertices;
    mesh->index_count += strip->index_count;
    return 1;
}
/* 13FF674: the bands of one kind, each between the running edge and the
 * edge less its width. */
static int pass(const road_config_t *cfg, const cr_stock_exit_road_strip_t *s, unsigned kind,
                float offset, cr_stock_exit_road_mesh_t *mesh) {
    if (degenerate(s)) {
        return 1;
    }
    float edge[2] = {s->edge[0], s->edge[1]};
    for (unsigned b = 0; b < s->band_count; ++b) {
        const cr_stock_exit_band_t *band = &s->bands[b];
        float upper[2] = {edge[0], edge[1]};
        edge[0] -= band->start;
        edge[1] -= band->end;
        if (band->kind != kind) {
            continue;
        }
        cr_stock_exit_strip_t strip;
        int ok;
        switch (kind) {
        case CR_EXIT_BAND_LANE:
            ok = cr_stock_exit_strip_offset_compile(&s->curve, s->depth, edge[0], edge[1], upper[0],
                                                    upper[1], cfg->road, offset, &strip);
            break;
        case CR_EXIT_BAND_DASH:
        case CR_EXIT_BAND_KIND_10:
            ok = cr_stock_exit_strip_offset_compile(&s->curve, s->depth, edge[0], edge[1], upper[0],
                                                    upper[1], cfg->between, offset, &strip);
            break;
        case CR_EXIT_BAND_RAMP:
            ok = cr_stock_exit_strip_offset_compile(&s->curve, s->depth, edge[0], edge[1], upper[0],
                                                    upper[1], cfg->ramp, offset, &strip);
            break;
        case CR_EXIT_BAND_HOV:
            ok = cr_stock_exit_strip_offset_compile(&s->curve, s->depth, edge[0], edge[1], upper[0],
                                                    upper[1], cfg->hov, offset, &strip);
            break;
        case CR_EXIT_BAND_TAPER_GAP:
            ok = cr_stock_exit_strip_band(&s->curve, s->depth, edge[0], edge[1], upper[0], upper[1],
                                          cfg->between, kind, cfg->lane, &strip);
            break;
        default:
            ok = cr_stock_exit_strip_band(&s->curve, s->depth, edge[0], edge[1], upper[0], upper[1],
                                          cfg->road, kind, cfg->lane, &strip);
            break;
        }
        if (!ok || !append(mesh, &strip, 0)) {
            return 0;
        }
    }
    return 1;
}
/* 13FF51C: outside the upper edge, and outside the edge left after every
 * band, with the transverse texture coordinate mirrored. */
static int border(const road_config_t *cfg, const cr_stock_exit_road_strip_t *s,
                  cr_stock_exit_road_mesh_t *mesh) {
    if (degenerate(s)) {
        return 1;
    }
    float start = 0, end = 0;
    for (unsigned b = 0; b < s->band_count; ++b) {
        start += s->bands[b].start;
        end += s->bands[b].end;
    }
    cr_stock_exit_strip_t strip;
    float lower[2] = {s->edge[0] - start, s->edge[1] - end};
    return cr_stock_exit_strip_offset_compile(&s->curve, s->depth, s->edge[0], s->edge[1],
                                              s->edge[0] + cfg->border, s->edge[1] + cfg->border,
                                              cfg->border_pattern, 0, &strip) &&
           append(mesh, &strip, 0) &&
           cr_stock_exit_strip_offset_compile(&s->curve, s->depth, lower[0] - cfg->border,
                                              lower[1] - cfg->border, lower[0], lower[1],
                                              cfg->border_pattern, 0, &strip) &&
           append(mesh, &strip, 1);
}
/* 136DBEC (kinds 0, 9) or 136DB34 (kinds 7, 6, 10) over one group. */
static int group(const road_config_t *cfg, const cr_stock_exit_road_t *road, unsigned first,
                 unsigned count, const unsigned *kinds, const unsigned *slots, unsigned kind_count,
                 float *offset, cr_stock_exit_road_meshes_t *out) {
    for (unsigned i = first; i < first + count; ++i) {
        const cr_stock_exit_road_strip_t *s = &road->strips[i];
        float length;
        for (unsigned k = 0; k < kind_count; ++k) {
            if (!pass(cfg, s, kinds[k], *offset, &out->slots[slots[k]])) {
                return 0;
            }
        }
        if (!cr_stock_exit_curve_native_length(&s->curve, s->depth, &length)) {
            return 0;
        }
        *offset += length;
    }
    return 1;
}
/* EB0668 (255): the width of a marking between lanes. */
static float marking_width(const road_config_t *cfg) {
    float width = 2 * cfg->border;
    if (cfg->rails) {
        width += cfg->guard;
    }
    return width * scale;
}
/* EB06B8: lane pitch. */
static float pitch(const road_config_t *cfg) {
    float margin = 2 * cfg->border;
    if (cfg->rails) {
        margin += cfg->guard;
    }
    float scaled = margin * scale;
    return cfg->lane + scaled;
}
/* 137B5CC: the last marked segment before the final one. */
static unsigned marked(const cr_stock_exit_axis_t *axis) {
    unsigned mid = axis->count - 1;
    for (unsigned i = 0; i + 1 < axis->count; ++i) {
        if (axis->segments[i].source_mark) {
            mid = i;
        }
    }
    return mid;
}
static float row_position(const cp_exit_row_t *row, unsigned stage) {
    return stage <= CP_EXIT_STAGE_ENTRANCE_END ? row->entrance : row->outgoing;
}
static unsigned row_width(const cp_exit_row_t *row, unsigned stage) {
    return stage <= CP_EXIT_STAGE_ENTRANCE_END ? row->entrance_width : row->outgoing_width;
}
static int add_band(cr_stock_exit_road_strip_t *s, float start, float end, unsigned kind) {
    if (s->band_count == CR_EXIT_ROAD_BAND_CAPACITY) {
        return 0;
    }
    s->bands[s->band_count++] = (cr_stock_exit_band_t){start, end, kind};
    return 1;
}
/* 1368E74: an event of the style on the given side of the row whose stages
 * overlap the open range. Native compares the row with the event count. */
static int event_on(const cp_exit_prepared_t *p, unsigned row, unsigned begin, unsigned end,
                    int style, int positive) {
    if (row >= p->event_count) {
        return 0;
    }
    for (unsigned i = 0; i < p->event_count; ++i) {
        const cp_exit_event_t *e = &p->events[i];
        if (e->style == style && e->row == (int)row && (e->position > 0) == positive &&
            e->last_stage > (int)begin && e->first_stage < (int)end) {
            return 1;
        }
    }
    return 0;
}
/* 1368F24 for leg 0: the row's own boundary or the next row's. */
static int boundary_event(const cp_exit_prepared_t *p, unsigned row, unsigned begin, unsigned end,
                          int style) {
    return event_on(p, row, begin, end, style, 0) || event_on(p, row + 1, begin, end, style, 1);
}
/* 136D67C: the lane band of one row on every strip of the group. */
static int lane_bands(cr_stock_exit_road_strip_t *strips, unsigned count, unsigned mid,
                      unsigned start, unsigned end, unsigned lane_kind, float lane, float gap) {
    for (unsigned i = 0; i < count; ++i) {
        cr_stock_exit_road_strip_t *s = &strips[i];
        int ok = 1;
        if (start == CP_EXIT_WIDTH_TOWARD_FIRST && end == CP_EXIT_WIDTH_FIXED) {
            if (i == mid) {
                ok = add_band(s, 0, lane, CR_EXIT_BAND_GROW_LANE_FIRST) &&
                     add_band(s, 0, gap, CR_EXIT_BAND_TAPER_GAP);
            } else if (i > mid) {
                ok = add_band(s, lane, lane, lane_kind);
            }
        } else if (start == CP_EXIT_WIDTH_TOWARD_LAST && end == CP_EXIT_WIDTH_FIXED) {
            if (i == mid) {
                ok = add_band(s, 0, gap, CR_EXIT_BAND_TAPER_GAP) &&
                     add_band(s, 0, lane, CR_EXIT_BAND_GROW_GAP_FIRST);
            } else if (i > mid) {
                ok = add_band(s, lane, lane, lane_kind);
            }
        } else if (start == CP_EXIT_WIDTH_FIXED && end == CP_EXIT_WIDTH_TOWARD_FIRST) {
            if (i == mid) {
                ok = add_band(s, lane, 0, CR_EXIT_BAND_SHRINK_LANE_FIRST) &&
                     add_band(s, gap, 0, CR_EXIT_BAND_TAPER_GAP);
            } else if (i < mid) {
                ok = add_band(s, lane, lane, lane_kind);
            }
        } else if (start == CP_EXIT_WIDTH_FIXED && end == CP_EXIT_WIDTH_TOWARD_LAST) {
            if (i == mid) {
                ok = add_band(s, gap, 0, CR_EXIT_BAND_TAPER_GAP) &&
                     add_band(s, lane, 0, CR_EXIT_BAND_SHRINK_GAP_FIRST);
            } else if (i < mid) {
                ok = add_band(s, lane, lane, lane_kind);
            }
        } else if (start == CP_EXIT_WIDTH_FIXED && end == CP_EXIT_WIDTH_FIXED) {
            ok = add_band(s, lane, lane, lane_kind);
        }
        if (!ok) {
            return 0;
        }
    }
    return 1;
}
static int prefix_axis(const cr_stock_kdk_t *doc, cr_stock_exit_axis_t *out) {
    static const char *const names[] = {"EntranceLength", "Shoulder1Length", "Ramp1Length"};
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    enum { SHOULDER = 1 };
    cr_stock_exit_axis_t result = {0};
    float start = 0;
    for (unsigned i = 0; i < CR_EXIT_AXIS_SEGMENTS; ++i) {
        cr_stock_exit_axis_segment_t *g = &result.segments[i];
        float length;
        if (!scalar(doc, names[i], &length) ||
            !cr_stock_exit_curve_build(start, length, 0, 0, identity, &g->curve)) {
            return 0;
        }
        g->nominal_length = length;
        g->depth = i == SHOULDER ? CR_EXIT_CURVE_BEND_DEPTH : CR_EXIT_CURVE_STRAIGHT_DEPTH;
        g->source_mark = i == SHOULDER;
        g->stage_begin = i;
        g->stage_end = i + 1;
        start += length;
    }
    result.count = CR_EXIT_AXIS_SEGMENTS;
    *out = result;
    return 1;
}
/* A2532C: the direction's first and last record. */
static int direction_rows(const cp_exit_leg_t *leg, unsigned direction, unsigned *first,
                          unsigned *last) {
    int found = 0;
    for (unsigned r = 0; r < leg->record_count; ++r) {
        if (leg->records[r].direction == direction) {
            if (!found) {
                *first = r;
            }
            *last = r;
            found = 1;
        }
    }
    return found;
}
static int leg_valid(const cp_exit_leg_t *leg, const cp_exit_prepared_t *prepared) {
    return leg->record_count && !leg->extra_count && prepared->row_count == leg->record_count &&
           !(leg->header & (CP_EXIT_HEADER_BIT1 | CP_EXIT_HEADER_BIT2)) && leg->direction_count &&
           leg->direction_count <= CP_EXIT_MODEL_DIRECTION_CAPACITY;
}
/* 13692C4: the route leaves a straight road to the bifurcation side. */
static int parallel_road(const cp_exit_leg_t *leg) {
    if (leg->direction_count != 2 || leg->directions[1] - leg->directions[0] != 1) {
        return 0;
    }
    if (leg->directions[0] == CP_EXIT_DIRECTION_STRAIGHT &&
        leg->recommended == CP_EXIT_DIRECTION_BIFURCATION_RIGHT) {
        return 1;
    }
    if (leg->directions[1] == CP_EXIT_DIRECTION_STRAIGHT &&
        leg->recommended == CP_EXIT_DIRECTION_BIFURCATION_LEFT) {
        return -1;
    }
    return 0;
}
/* OEM [0,360) angle of two successive turns. */
/* A26678: exactly bifurcation left, then right. */
/* A first leg whose directions are exactly bifurcation left then right
 * takes the bifurcation angles. Only a single maneuver also takes the
 * one-segment bifurcation axes; a linked one keeps the exit axes, and its
 * second leg the exit angles. */
static int bifurcation(const cp_exit_leg_t *leg) {
    return leg->direction_count == 2 && leg->directions[0] == CP_EXIT_DIRECTION_BIFURCATION_LEFT &&
           leg->directions[1] == CP_EXIT_DIRECTION_BIFURCATION_RIGHT;
}
int cr_stock_exit_road_axes(const cr_stock_kdk_t *doc, const cp_exit_model_t *model,
                            cr_stock_exit_collection_t out[CR_EXIT_ROAD_GROUP_CAPACITY],
                            unsigned *count) {
    cr_stock_exit_collection_t result[CR_EXIT_ROAD_GROUP_CAPACITY];
    float frame[16], linked_frame[16];
    if (!model || !out || !count || model->result != CP_EXIT_MODEL_OK || !model->leg_count ||
        model->leg_count > CP_EXIT_MODEL_LEG_CAPACITY) {
        return 0;
    }
    const cp_exit_leg_t *leg = &model->legs[0], *second = &model->legs[1];
    int linked = model->leg_count == 2;
    if (!leg_valid(leg, &model->prepared[0]) ||
        (linked && (!leg_valid(second, &model->prepared[1]) || leg->recommended < 0)) ||
        1 + leg->direction_count + (linked ? second->direction_count : 0) >
            CR_EXIT_ROAD_GROUP_CAPACITY) {
        return 0;
    }
    memset(result, 0, sizeof(result));
    result[0].last_row = model->prepared[0].row_count - 1;
    if (!prefix_axis(doc, &result[0].axis) ||
        !cr_stock_exit_curve_end_frame(&result[0].axis.segments[CR_EXIT_AXIS_SEGMENTS - 1].curve,
                                       frame)) {
        return 0;
    }
    /* 13795F8: the first leg's branches in direction order; with a second
     * maneuver, its route direction is that leg's entrance, then the second
     * leg's branches leave from the entrance's end. */
    unsigned n = 1;
    int side = 0;
    float turn = 0;
    for (unsigned d = 0; d < leg->direction_count; ++d) {
        cr_stock_exit_collection_t *c = &result[n++];
        unsigned direction = leg->directions[d];
        float angle;
        if (!(bifurcation(leg) ? cr_stock_exit_bifurcation_angle(doc, direction, &angle)
                               : cr_stock_exit_direction_angle(doc, direction, &angle))) {
            return 0;
        }
        if (linked && direction == (unsigned)leg->recommended) {
            c->leg = 1;
            c->first_row = 0;
            c->last_row = model->prepared[1].row_count - 1;
            side = parallel_road(leg);
            if (!(side ? cr_stock_exit_axis_parallel_entry(doc, side, frame, &c->axis)
                       : cr_stock_exit_axis_linked_entry(doc, angle, frame, &c->axis)) ||
                !cr_stock_exit_curve_end_frame(&c->axis.segments[c->axis.count - 1].curve,
                                               linked_frame)) {
                return 0;
            }
            /* The parallel road keeps its heading: the second leg's
             * branches add the route angle to their own, unwrapped. */
            turn = side ? angle : 0;
            continue;
        }
        if (!direction_rows(leg, direction, &c->first_row, &c->last_row) ||
            !(bifurcation(leg) && !linked
                  ? cr_stock_exit_axis_bifurcation(doc, angle, frame, &c->axis)
                  : cr_stock_exit_axis_single(doc, angle, frame, &c->axis))) {
            return 0;
        }
    }
    for (unsigned d = 0; linked && d < second->direction_count; ++d) {
        cr_stock_exit_collection_t *c = &result[n++];
        unsigned direction = second->directions[d];
        float angle;
        c->leg = 1;
        if (!direction_rows(second, direction, &c->first_row, &c->last_row) ||
            !cr_stock_exit_direction_angle(doc, direction, &angle) ||
            !cr_stock_exit_axis_linked_exit(doc, angle + turn, linked_frame, &c->axis)) {
            return 0;
        }
    }
    memcpy(out, result, sizeof(result));
    *count = n;
    return 1;
}
int cr_stock_exit_road_collection(const cr_stock_kdk_t *doc, const cp_exit_prepared_t *prepared,
                                  const cr_stock_exit_collection_t *c, cr_stock_exit_road_t *road) {
    /* Event styles drawn as bands, in the order 1370CEC queries them. */
    static const struct {
        int style;
        unsigned kind;
    } markings[] = {{CP_EXIT_STYLE_LANE, CR_EXIT_BAND_DASH},
                    {CP_EXIT_STYLE_BRANCH, CR_EXIT_BAND_RAMP},
                    {CP_EXIT_STYLE_INNER_FORK, CR_EXIT_BAND_TAPER_GAP},
                    {CP_EXIT_STYLE_KIND, CR_EXIT_BAND_KIND_10}};
    road_config_t cfg;
    if (!road || !prepared || !c || !c->axis.count || c->axis.count > CR_EXIT_AXIS_SEGMENTS ||
        c->leg >= CP_EXIT_MODEL_LEG_CAPACITY || c->first_row > c->last_row ||
        c->last_row >= prepared->row_count || road->group_count == CR_EXIT_ROAD_GROUP_CAPACITY ||
        c->axis.count > CR_EXIT_ROAD_STRIP_CAPACITY - road->count || !config(doc, &cfg)) {
        return 0;
    }
    unsigned count = c->axis.count, first = road->count;
    cr_stock_exit_road_strip_t *strips = &road->strips[first];
    float lane = cfg.lane * scale, half = lane * .5f, gap = marking_width(&cfg), step = pitch(&cfg);
    const cp_exit_row_t *edge_row = &prepared->rows[c->first_row];
    for (unsigned i = 0; i < count; ++i) {
        const cr_stock_exit_axis_segment_t *segment = &c->axis.segments[i];
        cr_stock_exit_road_strip_t *s = &strips[i];
        s->curve = segment->curve;
        s->depth = segment->depth;
        s->band_count = 0;
        float start = row_position(edge_row, segment->stage_begin) * step;
        float end = row_position(edge_row, segment->stage_end) * step;
        s->edge[0] = half + start;
        s->edge[1] = half + end;
    }
    unsigned mid = marked(&c->axis);
    unsigned first_stage = c->axis.segments[0].stage_begin;
    unsigned last_stage = c->axis.segments[count - 1].stage_end;
    for (unsigned r = c->first_row; r <= c->last_row; ++r) {
        const cp_exit_row_t *row = &prepared->rows[r];
        unsigned lane_kind =
            row->kind == CP_EXIT_KIND_FLAGGED ? CR_EXIT_BAND_HOV : CR_EXIT_BAND_LANE;
        if (!lane_bands(strips, count, mid, row_width(row, first_stage), row_width(row, last_stage),
                        lane_kind, lane, gap)) {
            return 0;
        }
        for (unsigned i = 0; i < count; ++i) {
            const cr_stock_exit_axis_segment_t *segment = &c->axis.segments[i];
            for (unsigned k = 0; k < sizeof(markings) / sizeof(markings[0]); ++k) {
                if (boundary_event(prepared, r, segment->stage_begin, segment->stage_end,
                                   markings[k].style) &&
                    !add_band(&strips[i], gap, gap, markings[k].kind)) {
                    return 0;
                }
            }
        }
    }
    road->count += count;
    road->group_legs[road->group_count] = c->leg;
    road->groups[road->group_count++] = count;
    return 1;
}
static int valid(const cr_stock_exit_road_t *road) {
    unsigned total = 0;
    if (!road->group_count || road->group_count > CR_EXIT_ROAD_GROUP_CAPACITY ||
        road->count > CR_EXIT_ROAD_STRIP_CAPACITY) {
        return 0;
    }
    for (unsigned g = 0; g < road->group_count; ++g) {
        if (road->group_legs[g] >= CP_EXIT_MODEL_LEG_CAPACITY || (!g && road->group_legs[g])) {
            return 0;
        }
        total += road->groups[g];
    }
    if (total != road->count) {
        return 0;
    }
    for (unsigned i = 0; i < road->count; ++i) {
        const cr_stock_exit_road_strip_t *s = &road->strips[i];
        if (s->band_count > CR_EXIT_ROAD_BAND_CAPACITY || !isfinite(s->edge[0]) ||
            !isfinite(s->edge[1])) {
            return 0;
        }
        for (unsigned b = 0; b < s->band_count; ++b) {
            if (!isfinite(s->bands[b].start) || !isfinite(s->bands[b].end) ||
                s->bands[b].kind >= CR_EXIT_BAND_KINDS) {
                return 0;
            }
        }
    }
    return 1;
}
int cr_stock_exit_road_emit(const cr_stock_kdk_t *doc, const cr_stock_exit_road_t *road,
                            cr_stock_exit_road_meshes_t *out) {
    static const unsigned road_kinds[] = {CR_EXIT_BAND_LANE, CR_EXIT_BAND_HOV};
    static const unsigned road_slots[] = {CR_EXIT_SLOT_ROAD, CR_EXIT_SLOT_HOV};
    static const unsigned marking_kinds[] = {CR_EXIT_BAND_DASH, CR_EXIT_BAND_RAMP,
                                             CR_EXIT_BAND_KIND_10};
    static const unsigned marking_slots[] = {CR_EXIT_SLOT_BETWEEN, CR_EXIT_SLOT_BETWEEN,
                                             CR_EXIT_SLOT_KIND_10};
    static const unsigned transition_kinds[] = {
        CR_EXIT_BAND_GROW_LANE_FIRST, CR_EXIT_BAND_SHRINK_LANE_FIRST, CR_EXIT_BAND_GROW_GAP_FIRST,
        CR_EXIT_BAND_SHRINK_GAP_FIRST, CR_EXIT_BAND_TAPER_GAP};
    road_config_t cfg;
    if (!out) {
        return 0;
    }
    for (unsigned i = 0; i < CR_EXIT_ROAD_SLOTS; ++i) {
        out->slots[i].vertex_count = out->slots[i].index_count = 0;
    }
    if (!road || !valid(road) || !config(doc, &cfg)) {
        return 0;
    }
    /* V offsets where each leg's groups start: the prefix end, and for the
     * second leg the end of its entrance, its first group. */
    float road_start[CP_EXIT_MODEL_LEG_CAPACITY] = {0},
          marking_start[CP_EXIT_MODEL_LEG_CAPACITY] = {0};
    int entered[CP_EXIT_MODEL_LEG_CAPACITY] = {0};
    unsigned first = 0;
    for (unsigned g = 0; g < road->group_count; ++g) {
        unsigned leg = road->group_legs[g];
        float road_offset = road_start[leg], marking_offset = marking_start[leg];
        if (!group(&cfg, road, first, road->groups[g], road_kinds, road_slots, 2, &road_offset,
                   out) ||
            !group(&cfg, road, first, road->groups[g], marking_kinds, marking_slots, 3,
                   &marking_offset, out)) {
            goto fail;
        }
        if (!g) {
            for (unsigned l = 0; l < CP_EXIT_MODEL_LEG_CAPACITY; ++l) {
                road_start[l] = road_offset;
                marking_start[l] = marking_offset;
            }
            entered[0] = 1;
        } else if (!entered[leg]) {
            road_start[leg] = road_offset;
            marking_start[leg] = marking_offset;
            entered[leg] = 1;
        }
        first += road->groups[g];
    }
    for (unsigned i = 0; i < road->count; ++i) {
        for (unsigned k = 0; k < sizeof(transition_kinds) / sizeof(transition_kinds[0]); ++k) {
            if (!pass(&cfg, &road->strips[i], transition_kinds[k], 0,
                      &out->slots[CR_EXIT_SLOT_TRANSITION])) {
                goto fail;
            }
        }
        if (!border(&cfg, &road->strips[i], &out->slots[CR_EXIT_SLOT_BORDER])) {
            goto fail;
        }
    }
    return 1;
fail:
    for (unsigned i = 0; i < CR_EXIT_ROAD_SLOTS; ++i) {
        out->slots[i].vertex_count = out->slots[i].index_count = 0;
    }
    return 0;
}

typedef struct {
    float ramp_width, triangle_width, triangle_length, shoulder, ramps;
} marking_config_t;
static int marking_config(const cr_stock_kdk_t *doc, marking_config_t *out) {
    return scalar(doc, "RampMarkingWidth", &out->ramp_width) &&
           scalar(doc, "TriangleMarkingWidth", &out->triangle_width) &&
           scalar(doc, "TriangleMarkingLength", &out->triangle_length) &&
           scalar(doc, "Shoulder1Length", &out->shoulder) &&
           visibility(doc, "RampMarkings", &out->ramps);
}
/* EB0BD0: the share of a shoulder at whose end a ramp marking lies. Native
 * builds a reference S-curve one lane pitch wide beside a straight one, both
 * sampled at bend depth, and takes the first sample whose spacing exceeds
 * the border plus half the ramp marking; none gives 0. */
static int ramp_share(const road_config_t *cfg, const marking_config_t *m, float *out) {
    /* Reference geometry of EB0BD0 (literals at EB0E6C..EB0E74). */
    static const float length = 100, arm = 10;
    float shift = pitch(cfg);
    cr_stock_exit_curve_t straight = {
        {{0, 0, 0}, {0, arm, 0}, {0, length - arm, 0}, {0, length, 0}}};
    cr_stock_exit_curve_t s_curve = {
        {{0, 0, 0}, {0, arm, 0}, {shift, length - arm, 0}, {shift, length, 0}}};
    cr_stock_kdk_path_t a, b;
    if (!cr_stock_exit_curve_normalize(&straight) || !cr_stock_exit_curve_normalize(&s_curve) ||
        !cr_stock_exit_curve_native_sample(&straight, CR_EXIT_CURVE_BEND_DEPTH, &a) ||
        !cr_stock_exit_curve_native_sample(&s_curve, CR_EXIT_CURVE_BEND_DEPTH, &b) ||
        a.count != b.count || a.count < 2) {
        return 0;
    }
    float limit = scale * cfg->border + m->ramp_width * .5f;
    *out = 0;
    for (size_t i = 0; i < a.count; ++i) {
        float x = a.points[i].x - b.points[i].x, y = a.points[i].y - b.points[i].y;
        if (limit < sqrtf(x * x + y * y)) {
            *out = 1 - (float)i / (float)(a.count - 1);
            break;
        }
    }
    return 1;
}
/* 1375080: the last `length` of the path, offset to the marking line, drawn
 * as strips `width` wide whose V advances by each piece's nominal length. */
static int marking(const road_config_t *cfg, const cr_stock_exit_axis_t *path, float a, float b,
                   float length, float width, float v_start, float pattern,
                   cr_stock_exit_road_mesh_t *mesh) {
    cr_stock_exit_axis_segment_t pieces[CR_EXIT_AXIS_SEGMENTS];
    unsigned count = 0, mid = marked(path);
    float step = pitch(cfg), start = step * a, end = step * b, half = width * .5f, along = 0;
    for (unsigned i = path->count; i-- > 0;) {
        const cr_stock_exit_axis_segment_t *segment = &path->segments[i];
        cr_stock_exit_axis_segment_t piece = *segment;
        if (!cr_stock_exit_curve_offset(&segment->curve, i > mid ? end : start,
                                        i >= mid ? end : start, &piece.curve)) {
            return 0;
        }
        float nominal = segment->nominal_length;
        if (along + nominal >= length) {
            if (along < length) {
                /* The final part of the piece, keeping its sampling depth. */
                float split = 1 - (length - along) / nominal;
                cr_stock_exit_curve_t first;
                if (!cr_stock_exit_curve_split(&piece.curve, split, &first, &piece.curve)) {
                    return 0;
                }
                piece.nominal_length = nominal * (1 - split);
                pieces[count++] = piece;
            }
        } else if (along < length) {
            pieces[count++] = piece;
        }
        along += nominal;
    }
    float v = v_start / pattern;
    for (unsigned j = count; j-- > 0;) {
        const cr_stock_exit_axis_segment_t *piece = &pieces[j];
        float next = v + piece->nominal_length / pattern;
        cr_stock_exit_strip_t strip;
        if (!cr_stock_exit_strip_range_compile(&piece->curve, piece->depth, -half, -half, half,
                                               half, v, next, &strip) ||
            !append(mesh, &strip, 0)) {
            return 0;
        }
        v = next;
    }
    return 1;
}
/* 137566C for one leg's events along its entrance path. */
static int leg_markings(const road_config_t *cfg, const marking_config_t *m, float share,
                        const cp_exit_prepared_t *prepared, const cr_stock_exit_axis_t *path,
                        cr_stock_exit_markings_t *out) {
    if (!path->count || path->count > CR_EXIT_AXIS_SEGMENTS ||
        prepared->event_count > CP_EXIT_MODEL_EVENT_CAPACITY) {
        return 0;
    }
    /* The ramp path: the entrance's last marked segment alone. */
    cr_stock_exit_axis_t shoulder = {1, {path->segments[marked(path)]}};
    for (unsigned i = 0; i < prepared->event_count; ++i) {
        const cp_exit_event_t *e = &prepared->events[i];
        int ok = 1;
        if (e->style != CP_EXIT_STYLE_BRANCH_BOUNDARY && e->style != CP_EXIT_STYLE_EDGE_FORK &&
            e->style != CP_EXIT_STYLE_EDGE_FORK_BRANCH) {
            continue;
        }
        if (e->row < 0 || (unsigned)e->row >= prepared->row_count || e->first_stage < 0 ||
            e->last_stage < 0) {
            return 0;
        }
        const cp_exit_row_t *row = &prepared->rows[e->row];
        float a = row_position(row, (unsigned)e->first_stage) + e->position;
        float b = row_position(row, (unsigned)e->last_stage) + e->position;
        if (e->style == CP_EXIT_STYLE_BRANCH_BOUNDARY) {
            ok = marking(cfg, path, a, b, m->triangle_length, m->triangle_width, 0,
                         m->triangle_length, &out->triangle);
        } else if (m->ramps) {
            float length = share * m->shoulder;
            ok = marking(cfg, &shoulder, a, b, length, m->ramp_width, -length,
                         e->style == CP_EXIT_STYLE_EDGE_FORK_BRANCH ? cfg->ramp : cfg->between,
                         &out->ramp);
        }
        if (!ok) {
            return 0;
        }
    }
    return 1;
}
int cr_stock_exit_road_markings(const cr_stock_kdk_t *doc, const cp_exit_model_t *model,
                                const cr_stock_exit_collection_t *collections, unsigned count,
                                cr_stock_exit_markings_t *out) {
    road_config_t cfg;
    marking_config_t m;
    float share;
    if (!out) {
        return 0;
    }
    out->ramp.vertex_count = out->ramp.index_count = 0;
    out->triangle.vertex_count = out->triangle.index_count = 0;
    if (!model || !collections || !count || collections[0].leg || !model->leg_count ||
        model->leg_count > CP_EXIT_MODEL_LEG_CAPACITY || !config(doc, &cfg) ||
        !marking_config(doc, &m) || !ramp_share(&cfg, &m, &share)) {
        return 0;
    }
    /* Each leg along its entrance: the prefix, then the first collection of
     * the second leg, which enters it. */
    for (unsigned leg = 0; leg < model->leg_count; ++leg) {
        const cr_stock_exit_collection_t *entrance = NULL;
        for (unsigned i = 0; i < count && !entrance; ++i) {
            if (collections[i].leg == leg) {
                entrance = &collections[i];
            }
        }
        if (!entrance ||
            !leg_markings(&cfg, &m, share, &model->prepared[leg], &entrance->axis, out)) {
            goto fail;
        }
    }
    return 1;
fail:
    out->ramp.vertex_count = out->ramp.index_count = 0;
    out->triangle.vertex_count = out->triangle.index_count = 0;
    return 0;
}

/* Appends the native samples of a curve; consecutive pieces keep their
 * shared endpoint twice, as 13730A0 does. */
static int arrow_part(cr_stock_kdk_path_t *out, const cr_stock_exit_curve_t *curve,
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
/* 13730A0: the row's centre line along a collection; with a length, the
 * collection ends in the arrow head and reports whether it did. */
static int arrow_collection(const cr_stock_exit_collection_t *c, const cp_exit_row_t *row,
                            float step, float length, float head, cr_stock_exit_arrow_route_t *out,
                            int *done) {
    for (unsigned i = 0; i < c->axis.count; ++i) {
        const cr_stock_exit_axis_segment_t *segment = &c->axis.segments[i];
        cr_stock_exit_curve_t curve;
        if (!cr_stock_exit_curve_offset(&segment->curve,
                                        row_position(row, segment->stage_begin) * step,
                                        row_position(row, segment->stage_end) * step, &curve)) {
            return 0;
        }
        if (!length || length >= segment->nominal_length) {
            if (!arrow_part(&out->body, &curve, segment->depth)) {
                return 0;
            }
            length -= length ? segment->nominal_length : 0;
            continue;
        }
        cr_stock_exit_curve_arrow_t cut;
        if (!cr_stock_exit_curve_arrow_cut(&curve, segment->depth, segment->nominal_length, length,
                                           head, &cut) ||
            !arrow_part(&out->body, &cut.shaft, segment->depth)) {
            return 0;
        }
        out->tip = cut.head.p[3];
        *done = 1;
        return 1;
    }
    return 1;
}
/* The 3D arrow branch of 13737AC without lane highlights; the flat and
 * highlight branches (136F724, 136F56C) are not ported. */
static int arrow_profile(const cr_stock_kdk_t *doc) {
    const cr_stock_kdk_entry_t *use = cr_stock_kdk_find(doc, "ArrowUse3DArrow");
    float highlights;
    return use && use->type == CR_STOCK_BOOL && use->count == 1 && use->numbers[0] &&
           visibility(doc, "LaneHighlights", &highlights) && !highlights;
}
int cr_stock_exit_road_arrows(const cr_stock_kdk_t *doc, const cp_exit_model_t *model,
                              const cr_stock_exit_collection_t *collections, unsigned count,
                              cr_stock_exit_arrow_route_t out[CR_EXIT_ROAD_ARROW_CAPACITY],
                              unsigned *arrow_count) {
    road_config_t cfg;
    float length, head;
    if (!arrow_count) {
        return 0;
    }
    *arrow_count = 0;
    if (!out || !model || !model->leg_count || model->leg_count > CP_EXIT_MODEL_LEG_CAPACITY ||
        !collections || !count || collections[0].leg || !arrow_profile(doc) || !config(doc, &cfg) ||
        !scalar(doc, "ArrowLength", &length) || !scalar(doc, "ArrowHeadLength", &head)) {
        return 0;
    }
    /* 13691F0: a forced row on any leg. */
    int forced = 0;
    for (unsigned l = 0; l < model->leg_count; ++l) {
        if (model->prepared[l].row_count != model->legs[l].record_count) {
            return 0;
        }
        for (unsigned r = 0; r < model->legs[l].record_count; ++r) {
            forced |= model->legs[l].records[r].forced;
        }
    }
    /* The second leg's entrance: its first collection, on the first leg's
     * route (13735D8 matches it by the linked direction). */
    unsigned entrance = count;
    for (unsigned c = 1; c < count && entrance == count; ++c) {
        if (collections[c].leg) {
            entrance = c;
        }
    }
    if ((model->leg_count > 1) != (entrance < count)) {
        return 0;
    }
    float step = pitch(&cfg);
    unsigned n = 0;
    /* 13737AC: the recommended rows of each leg in order, each along its own
     * leg (13735D8): the first leg along the prefix, the second along its
     * entrance, then the branch of the row's direction up to ArrowLength. */
    for (unsigned l = 0; l < model->leg_count; ++l) {
        const cp_exit_leg_t *leg = &model->legs[l];
        const cp_exit_prepared_t *prepared = &model->prepared[l];
        for (unsigned r = 0; r < prepared->row_count; ++r) {
            const cp_exit_record_t *record = &leg->records[r];
            const cp_exit_row_t *row = &prepared->rows[r];
            if (!record->recommended || (forced && !record->forced)) {
                continue;
            }
            if (n == CR_EXIT_ROAD_ARROW_CAPACITY) {
                return 0;
            }
            cr_stock_exit_arrow_route_t *arrow = &out[n];
            int done = 0;
            memset(arrow, 0, sizeof(*arrow));
            arrow->leg = l;
            arrow->row = r;
            if (!arrow_collection(&collections[l ? entrance : 0], row, step, 0, head, arrow,
                                  &done)) {
                return 0;
            }
            /* The branch collections of the row's direction on its leg (A2557C +24). */
            for (unsigned c = 1; c < count; ++c) {
                if (c == entrance || collections[c].leg != l || collections[c].axis.count == 0 ||
                    prepared->rows[collections[c].first_row].direction != row->direction) {
                    continue;
                }
                if (!arrow_collection(&collections[c], row, step, length, head, arrow, &done)) {
                    return 0;
                }
            }
            /* Only the first leg's route into a linked maneuver ends without
             * a head: native passes it to ArrowMesh with its 3D flag clear
             * and the tip unset. */
            if (!done && (l || model->leg_count == 1 || row->direction != leg->recommended)) {
                return 0;
            }
            arrow->head = done;
            ++n;
        }
    }
    *arrow_count = n;
    return 1;
}

/* Inserts into a sorted distinct list (EA2F68 sort, then unique). */
static void insert_sorted(float *list, unsigned *count, float value) {
    unsigned i = 0;
    while (i < *count && list[i] < value) {
        ++i;
    }
    if (i < *count && list[i] == value) {
        return;
    }
    memmove(list + i + 1, list + i, (*count - i) * sizeof(*list));
    list[i] = value;
    ++*count;
}
int cr_stock_exit_road_center(const cr_stock_kdk_t *doc, const cp_exit_model_t *model,
                              unsigned stage, float *out) {
    float preferred[CP_EXIT_MODEL_RECORD_CAPACITY], all[CP_EXIT_MODEL_RECORD_CAPACITY];
    unsigned n = 0, count = 0;
    road_config_t cfg;
    cr_stock_exitview_metrics_t metrics;
    if (!out || !model || !model->leg_count || stage > CP_EXIT_STAGE_END) {
        return 0;
    }
    const cp_exit_leg_t *leg = &model->legs[0];
    const cp_exit_prepared_t *prepared = &model->prepared[0];
    if (leg->extra_count || prepared->row_count != leg->record_count ||
        prepared->row_count > CP_EXIT_MODEL_RECORD_CAPACITY || !config(doc, &cfg) ||
        !cr_stock_exitview_metrics(doc, &metrics)) {
        return 0;
    }
    float step = pitch(&cfg);
    for (unsigned r = 0; r < prepared->row_count; ++r) {
        float x = step * row_position(&prepared->rows[r], stage);
        if (leg->records[r].recommended) {
            insert_sorted(preferred, &n, x);
        }
        insert_sorted(all, &count, x);
    }
    return cr_stock_exitview_center(preferred, n, all, count, metrics.half_width, out);
}
int cr_stock_exit_road_camera_center(const cr_stock_kdk_t *doc, const cp_exit_model_t *model,
                                     float *out) {
    cr_stock_exitview_metrics_t metrics;
    float entrance, outgoing;
    if (!out || !cr_stock_exit_road_center(doc, model, CP_EXIT_STAGE_ENTRANCE, &entrance) ||
        !cr_stock_exit_road_center(doc, model, CP_EXIT_STAGE_OUTGOING, &outgoing) ||
        !cr_stock_exitview_metrics(doc, &metrics)) {
        return 0;
    }
    *out = metrics.pitch < fabsf(outgoing - entrance) ? (entrance + outgoing) * 0.5f : entrance;
    return 1;
}
