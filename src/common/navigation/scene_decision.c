#include "scene_decision.h"
#include <math.h>
#include <string.h>
static void put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}
static void put64(unsigned char *p, uint64_t v) {
    put32(p, (uint32_t)(v >> 32));
    put32(p + 4, (uint32_t)v);
}
static uint32_t get32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint64_t get64(const unsigned char *p) {
    return ((uint64_t)get32(p) << 32) | get32(p + 4);
}
static void putfloat(unsigned char *p, float f) {
    uint32_t v;
    memcpy(&v, &f, sizeof(v));
    put32(p, v);
}
static float getfloat(const unsigned char *p) {
    uint32_t v = get32(p);
    float f;
    memcpy(&f, &v, sizeof(f));
    return f;
}
/* Header word offsets are part of this internal wire format, not C layout. */
enum {
    H_MAGIC = 0,
    H_VERSION = 4,
    H_ROUTE = 8,
    H_MANEUVER = 16,
    H_KEY = 24,
    H_VIEW = 32,
    H_FLAGS = 36,
    H_CLASS = 40,
    H_NODE = 44,
    H_ENTRY_EDGE = 48,
    H_EXIT_EDGE = 52,
    H_COUNT = 56,
    H_ENTRY = 60,
    H_EXIT = 64,
    H_STYLE_EPOCH = 68,
    H_STYLE_FIX = 76,
    H_ICON = 132
};
static int axis_angle(const cr_stock_kdk_path_t *axis, int *out) {
    if (axis->count < 2) {
        return 0;
    }
    for (size_t i = 1; i < axis->count; ++i) {
        double x = axis->points[i].x - axis->points[0].x, y = axis->points[i].y - axis->points[0].y;
        if (hypot(x, y) > 0.001) {
            *out =
                (int)lround(atan2(x, y) * 180.0 * CR_HUD_MAP_ANGLE_SCALE / 3.14159265358979323846);
            return 1;
        }
    }
    return 0;
}
/* Copies an identifier into its zero-padded wire field; 0 if it does not fit. */
static int put_identifier(unsigned char *p, const char *text) {
    const char *end = memchr(text, 0, CP_EXIT_IDENTIFIER_CAPACITY);
    if (!end) {
        return 0;
    }
    memcpy(p, text, (size_t)(end - text));
    return 1;
}
/* Length of a valid identifier field, or -1: identifier characters, then
 * zeros to the end of the field (at least one terminator). */
static int identifier_length(const unsigned char *p) {
    int n = 0;
    while (n < CP_SCENE_EXIT_ID_BYTES && p[n]) {
        unsigned char c = p[n++];
        if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F') && c != CP_EXIT_ID_TOKEN_SEPARATOR &&
            c != CP_EXIT_ID_SECTION_SEPARATOR) {
            return -1;
        }
    }
    if (n >= CP_EXIT_IDENTIFIER_CAPACITY) {
        return -1;
    }
    for (int i = n; i < CP_SCENE_EXIT_ID_BYTES; ++i) {
        if (p[i]) {
            return -1;
        }
    }
    return n;
}
static void phone_hud(const cp_guidance_diagram_t *d, unsigned char *p) {
    if (!d->valid || !d->count || d->count > CP_SCENE_HUD_MAX_SIDES) {
        return;
    }
    put32(p + H_FLAGS, get32(p + H_FLAGS) | CP_SCENE_HUD | CP_SCENE_HUD_PHONE);
    put32(p + CP_SCENE_HUD_EXIT, (uint32_t)(d->exit_angle * CR_HUD_MAP_ANGLE_SCALE));
    put32(p + CP_SCENE_HUD_COUNT, d->count);
    for (unsigned i = 0; i < d->count; ++i) {
        put32(p + CP_SCENE_HUD_SIDES + i * CP_SCENE_WORD_BYTES,
              (uint32_t)(d->sides[i] * CR_HUD_MAP_ANGLE_SCALE));
    }
}
size_t cp_scene_encode(const cp_scene_decision_t *s, unsigned char *p, size_t cap) {
    const cr_stock_psf_scene_t *m = &s->map;
    size_t n = CP_SCENE_HEADER_BYTES;
    if (cap < n || m->count > CR_PSF_SCENE_ROADS) {
        return 0;
    }
    memset(p, 0, n);
    put32(p + H_MAGIC, CP_SCENE_MAGIC);
    put32(p + H_VERSION, CP_SCENE_VERSION);
    put64(p + H_ROUTE, s->route);
    put64(p + H_MANEUVER, s->maneuver);
    put32(p + H_VIEW, s->view);
    put32(p + H_FLAGS, (s->active ? CP_SCENE_ACTIVE : 0) | (m->key ? CP_SCENE_MAP : 0) |
                           (s->style.valid ? CP_SCENE_STYLE : 0) |
                           (s->diagram.valid ? CP_SCENE_DIAGRAM : 0));
    put32(p + H_CLASS, s->style.road_class);
    put64(p + H_STYLE_EPOCH, s->style.source_epoch);
    put64(p + H_STYLE_FIX, s->style.fix_ms);
    if (s->lanes.count > CR_LANE_CAPACITY) {
        return 0;
    }
    put32(p + CP_SCENE_LANE_COUNT, s->lanes.count);
    put32(p + CP_SCENE_LANE_SHOWING, s->lanes.showing);
    put32(p + CP_SCENE_LANE_COMPLETE, s->lanes.complete);
    put32(p + CP_SCENE_LANE_EVENT, (uint32_t)s->lanes.event_index);
    put32(p + CP_SCENE_AVAILABLE, s->available_views);
    put32(p + CP_SCENE_EXIT_RECOMMENDED, s->exit_recommended);
    put32(p + CP_SCENE_EXIT_DIRECTION, s->exit_direction);
    for (unsigned i = 0; i < CR_LANE_CAPACITY; ++i) {
        put32(p + CP_SCENE_EXIT_DIRECTIONS + i * CP_SCENE_WORD_BYTES, s->exit_directions[i]);
        put32(p + CP_SCENE_EXIT_SECONDARY + i * CP_SCENE_WORD_BYTES, s->exit_secondary[i]);
    }
    if (!put_identifier(p + CP_SCENE_EXIT_GENERAL, s->exit_identifiers.general) ||
        !put_identifier(p + CP_SCENE_EXIT_REDUCED, s->exit_identifiers.reduced)) {
        return 0;
    }
    if (s->diagram.valid) {
        if (s->diagram.count > MAX_JUNCTION_ANGLES ||
            s->diagram.exit_angle <= -CP_SCENE_HALF_TURN_DEG ||
            s->diagram.exit_angle >= CP_SCENE_HALF_TURN_DEG) {
            return 0;
        }
        for (unsigned i = 0; i < s->diagram.count; ++i) {
            if (s->diagram.sides[i] <= -CP_SCENE_HALF_TURN_DEG ||
                s->diagram.sides[i] >= CP_SCENE_HALF_TURN_DEG) {
                return 0;
            }
        }
        put32(p + CP_SCENE_DIAGRAM_EXIT, (uint32_t)s->diagram.exit_angle);
        put32(p + CP_SCENE_DIAGRAM_COUNT, s->diagram.count);
        for (unsigned i = 0; i < s->diagram.count; ++i) {
            put32(p + CP_SCENE_DIAGRAM_SIDES + i * CP_SCENE_WORD_BYTES,
                  (uint32_t)s->diagram.sides[i]);
        }
    }
    for (unsigned i = 0; i < s->lanes.count; ++i) {
        const cr_lane_record_t *lane = &s->lanes.lanes[i];
        if (cap - n < CP_SCENE_LANE_BYTES || lane->angle_count > CR_LANE_ANGLE_CAPACITY) {
            return 0;
        }
        memset(p + n, 0, CP_SCENE_LANE_BYTES);
        put32(p + n + CP_SCENE_LANE_POSITION, lane->position);
        put32(p + n + CP_SCENE_LANE_STATUS, lane->status);
        put32(p + n + CP_SCENE_LANE_PRIMARY, (uint32_t)(int32_t)lane->primary);
        put32(p + n + CP_SCENE_LANE_ANGLES, lane->angle_count);
        for (unsigned j = 0; j < lane->angle_count; ++j) {
            put32(p + n + CP_SCENE_LANE_VALUES + j * CP_SCENE_WORD_BYTES,
                  (uint32_t)(int32_t)lane->angles[j]);
        }
        n += CP_SCENE_LANE_BYTES;
    }
    if (!m->key) {
        phone_hud(&s->diagram, p);
        return n;
    }
    put32(p + H_ICON, m->icon);
    put64(p + H_KEY, m->key);
    put32(p + H_NODE, m->node_id);
    put32(p + H_ENTRY_EDGE, m->entry_edge_id);
    put32(p + H_EXIT_EDGE, m->exit_edge_id);
    put32(p + H_COUNT, (uint32_t)m->count);
    put32(p + H_ENTRY, (uint32_t)m->entrance);
    put32(p + H_EXIT, (uint32_t)m->exit);
    if (m->count >= 3 && m->count <= CP_SCENE_HUD_MAX_SIDES + 2 && m->entrance < m->count &&
        m->exit < m->count) {
        int angle = 0;
        unsigned sides = 0, valid = axis_angle(&m->roads[m->exit].axis, &angle);
        put32(p + CP_SCENE_HUD_EXIT, (uint32_t)angle);
        for (size_t i = 0; i < m->count; ++i) {
            if (i != m->entrance && i != m->exit) {
                if (!axis_angle(&m->roads[i].axis, &angle)) {
                    valid = 0;
                }
                put32(p + CP_SCENE_HUD_SIDES + sides++ * CP_SCENE_WORD_BYTES, (uint32_t)angle);
            }
        }
        if (valid) {
            put32(p + CP_SCENE_HUD_COUNT, sides);
            put32(p + H_FLAGS, get32(p + H_FLAGS) | CP_SCENE_HUD);
        } else {
            memset(p + CP_SCENE_HUD_EXIT, 0,
                   CP_SCENE_HUD_SIDES + CP_SCENE_HUD_MAX_SIDES * CP_SCENE_WORD_BYTES -
                       CP_SCENE_HUD_EXIT);
        }
    }
    for (size_t i = 0; i < m->count; ++i) {
        const cr_stock_kdk_road_t *r = m->roads + i;
        if (r->axis.count > CR_STOCK_KDK_MAX_POINTS ||
            cap - n < CP_SCENE_ROAD_HEADER_BYTES + r->axis.count * CP_SCENE_POINT_BYTES) {
            return 0;
        }
        put32(p + n + CP_SCENE_ROAD_CLASS, r->road_class);
        put32(p + n + CP_SCENE_ROAD_LANES, r->lane_count);
        put32(p + n + CP_SCENE_ROAD_POINTS, (uint32_t)r->axis.count);
        n += CP_SCENE_ROAD_HEADER_BYTES;
        for (size_t j = 0; j < r->axis.count; ++j) {
            putfloat(p + n + CP_SCENE_POINT_X, r->axis.points[j].x);
            putfloat(p + n + CP_SCENE_POINT_Y, r->axis.points[j].y);
            putfloat(p + n + CP_SCENE_POINT_Z, r->axis.points[j].z);
            n += CP_SCENE_POINT_BYTES;
        }
    }
    if (!(get32(p + H_FLAGS) & CP_SCENE_HUD)) {
        phone_hud(&s->diagram, p);
    }
    return n;
}
int cp_scene_decode(const unsigned char *p, size_t n, cp_scene_decision_t *out) {
    if (n < CP_SCENE_HEADER_BYTES || n > CP_SCENE_MAX_BYTES ||
        get32(p + H_MAGIC) != CP_SCENE_MAGIC || get32(p + H_VERSION) != CP_SCENE_VERSION) {
        return 0;
    }
    unsigned flags = get32(p + H_FLAGS), view = get32(p + H_VIEW), count = get32(p + H_COUNT);
    unsigned lane_count = get32(p + CP_SCENE_LANE_COUNT), available = get32(p + CP_SCENE_AVAILABLE);
    if (view >= CP_VIEW_COUNT || lane_count > CR_LANE_CAPACITY ||
        get32(p + CP_SCENE_LANE_SHOWING) > 1 || get32(p + CP_SCENE_LANE_COMPLETE) > 1 ||
        (available & ~((1u << CP_VIEW_COUNT) - 2u)) || (view && !(available & (1u << view)))) {
        return 0;
    }
    size_t lane_end = CP_SCENE_HEADER_BYTES + lane_count * CP_SCENE_LANE_BYTES;
    if (n < lane_end) {
        return 0;
    }
    for (unsigned i = 0; i < lane_count; ++i) {
        const unsigned char *l = p + CP_SCENE_HEADER_BYTES + i * CP_SCENE_LANE_BYTES;
        if (get32(l + CP_SCENE_LANE_POSITION) > UINT16_MAX ||
            get32(l + CP_SCENE_LANE_STATUS) > UINT8_MAX ||
            get32(l + CP_SCENE_LANE_ANGLES) > CR_LANE_ANGLE_CAPACITY ||
            (int32_t)get32(l + CP_SCENE_LANE_PRIMARY) < INT16_MIN ||
            (int32_t)get32(l + CP_SCENE_LANE_PRIMARY) > INT16_MAX) {
            return 0;
        }
        for (unsigned j = 0; j < CR_LANE_ANGLE_CAPACITY; ++j) {
            int32_t angle = (int32_t)get32(l + CP_SCENE_LANE_VALUES + j * CP_SCENE_WORD_BYTES);
            if (angle < INT16_MIN || angle > INT16_MAX ||
                (j >= get32(l + CP_SCENE_LANE_ANGLES) && angle)) {
                return 0;
            }
        }
    }

    if (flags & ~CP_SCENE_FLAGS || view >= CP_VIEW_COUNT || count > CR_PSF_SCENE_ROADS) {
        return 0;
    }
    unsigned recommended = get32(p + CP_SCENE_EXIT_RECOMMENDED);
    unsigned direction = get32(p + CP_SCENE_EXIT_DIRECTION);
    if (view == CP_VIEW_EXIT) {
        if (!(flags & CP_SCENE_ACTIVE) || !direction || direction >= CP_EXIT_DIRECTION_COUNT ||
            !lane_count || !recommended || (recommended >> lane_count) ||
            !get32(p + CP_SCENE_LANE_SHOWING) || !get32(p + CP_SCENE_LANE_COMPLETE)) {
            return 0;
        }
    } else if (recommended || direction) {
        return 0;
    }
    cp_exit_lane_fan_t fan = {0};
    fan.count = lane_count;
    for (unsigned i = 0; i < CR_LANE_CAPACITY; ++i) {
        unsigned d = get32(p + CP_SCENE_EXIT_DIRECTIONS + i * CP_SCENE_WORD_BYTES);
        unsigned e = get32(p + CP_SCENE_EXIT_SECONDARY + i * CP_SCENE_WORD_BYTES);
        if (view == CP_VIEW_EXIT && i < lane_count) {
            unsigned status =
                get32(p + CP_SCENE_HEADER_BYTES + i * CP_SCENE_LANE_BYTES + CP_SCENE_LANE_STATUS);
            if ((status != CR_LANE_POSSIBLE && status != CR_LANE_RECOMMENDED) ||
                (!!(recommended & (1u << i)) != (status == CR_LANE_RECOMMENDED)) ||
                ((recommended & (1u << i)) && d != direction && e != direction)) {
                return 0;
            }
            fan.directions[i] = d;
            fan.secondary[i] = e;
        } else if (d || e) {
            return 0;
        }
    }
    if (view == CP_VIEW_EXIT && !cp_exit_fan_branches(&fan)) {
        return 0;
    }
    int general = identifier_length(p + CP_SCENE_EXIT_GENERAL);
    int reduced = identifier_length(p + CP_SCENE_EXIT_REDUCED);
    if (general < 0 || reduced < 0 || (view != CP_VIEW_EXIT && (general || reduced))) {
        return 0;
    }
    unsigned diagram_count = get32(p + CP_SCENE_DIAGRAM_COUNT);
    int diagram_exit = (int32_t)get32(p + CP_SCENE_DIAGRAM_EXIT);
    if (flags & CP_SCENE_DIAGRAM) {
        if (!(flags & CP_SCENE_ACTIVE) || diagram_count > MAX_JUNCTION_ANGLES ||
            diagram_exit <= -CP_SCENE_HALF_TURN_DEG || diagram_exit >= CP_SCENE_HALF_TURN_DEG) {
            return 0;
        }
    } else if (diagram_count || diagram_exit) {
        return 0;
    }
    for (unsigned i = 0; i < MAX_JUNCTION_ANGLES; ++i) {
        int a = (int32_t)get32(p + CP_SCENE_DIAGRAM_SIDES + i * CP_SCENE_WORD_BYTES);
        if (i < diagram_count) {
            if (a <= -CP_SCENE_HALF_TURN_DEG || a >= CP_SCENE_HALF_TURN_DEG || a == diagram_exit ||
                (i &&
                 a <= (int32_t)get32(p + CP_SCENE_DIAGRAM_SIDES + (i - 1) * CP_SCENE_WORD_BYTES))) {
                return 0;
            }
        } else if (a) {
            return 0;
        }
    }
    if ((flags & CP_SCENE_HUD_PHONE) && !(flags & CP_SCENE_HUD)) {
        return 0;
    }
    if ((flags & CP_SCENE_ACTIVE) && (!get64(p + H_ROUTE) || !get64(p + H_MANEUVER))) {
        return 0;
    }
    if ((flags & (CP_SCENE_MAP | CP_SCENE_STYLE)) && !(flags & CP_SCENE_ACTIVE)) {
        return 0;
    }
    if ((flags & CP_SCENE_STYLE) && get32(p + H_CLASS) >= CR_STOCK_KDK_ROAD_CLASSES) {
        return 0;
    }
    if (get32(p + H_ICON) >= ICON_COUNT) {
        return 0;
    }
    if (flags & CP_SCENE_MAP) {
        if (!get64(p + H_KEY) || count < 2 || get32(p + H_ENTRY) >= count ||
            get32(p + H_EXIT) >= count || get32(p + H_ENTRY) == get32(p + H_EXIT)) {
            return 0;
        }
    } else if (count || get64(p + H_KEY) || n != lane_end) {
        return 0;
    }
    unsigned sides = get32(p + CP_SCENE_HUD_COUNT);
    if (flags & CP_SCENE_HUD) {
        int32_t exit = (int32_t)get32(p + CP_SCENE_HUD_EXIT);
        int phone = !!(flags & CP_SCENE_HUD_PHONE);
        if ((phone ? (!(flags & CP_SCENE_DIAGRAM) || sides != diagram_count ||
                      exit != diagram_exit * CR_HUD_MAP_ANGLE_SCALE)
                   : (!(flags & CP_SCENE_MAP) || sides != count - CR_HUD_MAP_ROUTE_ENDS)) ||
            sides < CR_HUD_MAP_MIN_SIDES || sides > CP_SCENE_HUD_MAX_SIDES ||
            exit < -CP_SCENE_HALF_TURN_DEG * CR_HUD_MAP_ANGLE_SCALE ||
            exit > CP_SCENE_HALF_TURN_DEG * CR_HUD_MAP_ANGLE_SCALE) {
            return 0;
        }
        for (unsigned i = 0; i < sides; ++i) {
            int32_t a = (int32_t)get32(p + CP_SCENE_HUD_SIDES + i * CP_SCENE_WORD_BYTES);
            if ((phone &&
                 a != (int32_t)get32(p + CP_SCENE_DIAGRAM_SIDES + i * CP_SCENE_WORD_BYTES) *
                          CR_HUD_MAP_ANGLE_SCALE) ||
                a < -CP_SCENE_HALF_TURN_DEG * CR_HUD_MAP_ANGLE_SCALE ||
                a > CP_SCENE_HALF_TURN_DEG * CR_HUD_MAP_ANGLE_SCALE) {
                return 0;
            }
        }
    } else if (sides) {
        return 0;
    }
    size_t at = lane_end;
    /* Validate complete byte stream before changing caller-owned state. */
    for (unsigned i = 0; i < count; ++i) {
        if (n - at < CP_SCENE_ROAD_HEADER_BYTES) {
            return 0;
        }
        unsigned points = get32(p + at + CP_SCENE_ROAD_POINTS);
        if (get32(p + at + CP_SCENE_ROAD_CLASS) >= CR_STOCK_KDK_ROAD_CLASSES || points < 2 ||
            points > CR_STOCK_KDK_MAX_POINTS) {
            return 0;
        }
        at += CP_SCENE_ROAD_HEADER_BYTES;
        if (n - at < points * CP_SCENE_POINT_BYTES) {
            return 0;
        }
        for (unsigned j = 0; j < points * CP_SCENE_POINT_BYTES; j += CP_SCENE_WORD_BYTES) {
            if (!isfinite(getfloat(p + at + j))) {
                return 0;
            }
        }
        at += points * CP_SCENE_POINT_BYTES;
    }
    if (at != n) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->route = get64(p + H_ROUTE);
    out->maneuver = get64(p + H_MANEUVER);
    out->view = (cp_guidance_view_t)view;
    out->active = !!(flags & CP_SCENE_ACTIVE);
    out->style.source_epoch = get64(p + H_STYLE_EPOCH);
    out->style.fix_ms = get64(p + H_STYLE_FIX);
    out->style.valid = !!(flags & CP_SCENE_STYLE);
    out->style.road_class = get32(p + H_CLASS);
    out->style.route_generation = out->route;
    out->style.maneuver_generation = out->maneuver;
    out->available_views = available;
    out->exit_recommended = recommended;
    out->exit_direction = direction;
    for (unsigned i = 0; i < lane_count; ++i) {
        out->exit_directions[i] = get32(p + CP_SCENE_EXIT_DIRECTIONS + i * CP_SCENE_WORD_BYTES);
        out->exit_secondary[i] = get32(p + CP_SCENE_EXIT_SECONDARY + i * CP_SCENE_WORD_BYTES);
    }
    memcpy(out->exit_identifiers.general, p + CP_SCENE_EXIT_GENERAL, (size_t)general);
    memcpy(out->exit_identifiers.reduced, p + CP_SCENE_EXIT_REDUCED, (size_t)reduced);
    out->diagram.valid = !!(flags & CP_SCENE_DIAGRAM);
    out->diagram.exit_angle = diagram_exit;
    out->diagram.count = diagram_count;
    for (unsigned i = 0; i < diagram_count; ++i) {
        out->diagram.sides[i] =
            (int32_t)get32(p + CP_SCENE_DIAGRAM_SIDES + i * CP_SCENE_WORD_BYTES);
    }
    out->lanes.count = (uint8_t)lane_count;
    out->lanes.showing = (uint8_t)get32(p + CP_SCENE_LANE_SHOWING);
    out->lanes.complete = (uint8_t)get32(p + CP_SCENE_LANE_COMPLETE);
    out->lanes.event_index = (int32_t)get32(p + CP_SCENE_LANE_EVENT);
    for (unsigned i = 0; i < lane_count; ++i) {
        const unsigned char *l = p + CP_SCENE_HEADER_BYTES + i * CP_SCENE_LANE_BYTES;
        cr_lane_record_t *dst = out->lanes.lanes + i;
        dst->position = (uint16_t)get32(l + CP_SCENE_LANE_POSITION);
        dst->status = (uint8_t)get32(l + CP_SCENE_LANE_STATUS);
        dst->primary = (int16_t)get32(l + CP_SCENE_LANE_PRIMARY);
        dst->angle_count = (uint8_t)get32(l + CP_SCENE_LANE_ANGLES);
        for (unsigned j = 0; j < dst->angle_count; ++j) {
            dst->angles[j] = (int16_t)get32(l + CP_SCENE_LANE_VALUES + j * CP_SCENE_WORD_BYTES);
        }
    }
    cr_stock_psf_scene_t *m = &out->map;
    m->route_generation = out->route;
    m->maneuver_generation = out->maneuver;
    m->icon = get32(p + H_ICON);
    m->key = get64(p + H_KEY);
    m->node_id = get32(p + H_NODE);
    m->entry_edge_id = get32(p + H_ENTRY_EDGE);
    m->exit_edge_id = get32(p + H_EXIT_EDGE);
    m->count = count;
    m->entrance = get32(p + H_ENTRY);
    m->exit = get32(p + H_EXIT);
    at = lane_end;
    for (unsigned i = 0; i < count; ++i) {
        cr_stock_kdk_road_t *r = m->roads + i;
        r->road_class = get32(p + at + CP_SCENE_ROAD_CLASS);
        r->lane_count = get32(p + at + CP_SCENE_ROAD_LANES);
        r->axis.count = get32(p + at + CP_SCENE_ROAD_POINTS);
        at += CP_SCENE_ROAD_HEADER_BYTES;
        for (size_t j = 0; j < r->axis.count; ++j) {
            r->axis.points[j].x = getfloat(p + at + CP_SCENE_POINT_X);
            r->axis.points[j].y = getfloat(p + at + CP_SCENE_POINT_Y);
            r->axis.points[j].z = getfloat(p + at + CP_SCENE_POINT_Z);
            at += CP_SCENE_POINT_BYTES;
        }
    }
    return 1;
}
int cp_scene_receive(cp_scene_decoder_t *d, const cr_cmd_t *cmd) {
    uint32_t token = get32(cmd->payload + CP_SCENE_TOKEN_OFFSET);
    if (cmd->cmd == CMD_SCENE_BEGIN) {
        d->used = 0;
        d->size = get32(cmd->payload + CP_SCENE_SIZE_OFFSET);
        d->token = token;
        if (cmd->flags || !token || d->size < CP_SCENE_HEADER_BYTES ||
            d->size > CP_SCENE_MAX_BYTES) {
            d->token = 0;
        }
    } else if (cmd->cmd == CMD_SCENE_DATA) {
        size_t offset = get32(cmd->payload + CP_SCENE_SIZE_OFFSET), bytes = d->size - d->used;
        if (bytes > CP_SCENE_CHUNK_BYTES) {
            bytes = CP_SCENE_CHUNK_BYTES;
        }
        if (cmd->flags || !token || token != d->token || offset != d->used || !bytes) {
            d->token = 0;
            return 0;
        }
        memcpy(d->bytes + d->used, cmd->payload + CP_SCENE_DATA_OFFSET, bytes);
        d->used += bytes;
    } else if (cmd->cmd == CMD_SCENE_COMMIT) {
        int valid = !cmd->flags && token && token == d->token && d->used == d->size &&
                    cp_scene_decode(d->bytes, d->size, &d->current);
        d->token = 0;
        if (valid) {
            d->ready = 1;
            return 1;
        }
    }
    return 0;
}
