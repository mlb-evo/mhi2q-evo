#include "exit_records.h"
#include <limits.h>
#include <string.h>

/* Lane bitmask object A24050/A23F64. Shape values are native (+8) and are
 * also passed as the range mode of A240E0/A2413C/A241AC. */
enum {
    SHAPE_ALL = 0,        /* lanes 0..count-1 */
    SHAPE_TO_LAST = 1,    /* one block ending at lane count-1 */
    SHAPE_FROM_FIRST = 2, /* one block starting at lane 0 */
    SHAPE_INNER = 3,
    SHAPE_EMPTY = 4,
    SHAPE_GAP = 5 /* not one contiguous block */
};
enum { MASK_BITS = 32, ABSENT = -1 };
typedef struct {
    int count, first, last, shape;
    uint32_t mask;
} lane_mask_t;

static int mask_bit(uint32_t mask, int lane) {
    return (mask >> ((unsigned)lane % MASK_BITS)) & 1u;
}
static lane_mask_t lane_mask(const cp_exit_lane_mask_t *source) {
    lane_mask_t m = {source->count ? source->count : 1, ABSENT, ABSENT, SHAPE_EMPTY, source->mask};
    for (int i = 0; i < m.count; ++i) {
        if (mask_bit(m.mask, i)) {
            m.last = i;
            if (m.first == ABSENT) {
                m.first = i;
            }
        }
    }
    if (m.first < 0 || m.last < 0) {
        return m;
    }
    for (int i = m.first; i <= m.last; ++i) {
        if (!mask_bit(m.mask, i)) {
            m.shape = SHAPE_GAP;
        }
    }
    if (m.shape == SHAPE_GAP) {
        return m;
    }
    if (m.first == 0) {
        m.shape = m.last == m.count - 1 ? SHAPE_ALL : SHAPE_FROM_FIRST;
    } else {
        m.shape = m.last == m.count - 1 ? SHAPE_TO_LAST : SHAPE_INNER;
    }
    return m;
}
static int has_before(const lane_mask_t *m) { /* A24088 */
    return m->first > 0;
}
static int has_after(const lane_mask_t *m) { /* A2409C */
    return m->last < m->count - 1 && m->last >= 0;
}
static int non_empty(const lane_mask_t *m) { /* A240C0 */
    return m->first >= 0 && m->last >= 0;
}
static int lane_set(const lane_mask_t *m, long lane) { /* A24220 */
    return lane >= 0 && lane < m->count && mask_bit(m->mask, (int)lane);
}
/* Lane used when the mask has no block, by the other mask's shape. */
static int fallback_lane(const lane_mask_t *m, int mode, int middle) {
    if (mode == SHAPE_TO_LAST) {
        return m->count - 1;
    }
    return mode == SHAPE_FROM_FIRST ? 0 : middle;
}
static void range_before(const lane_mask_t *m, int mode, int *lo, int *hi) { /* A240E0 */
    *lo = 0;
    if (m->first > 0) {
        *hi = m->first - 1;
    } else if (m->first == 0) {
        *hi = 0;
    } else {
        *hi = fallback_lane(m, mode, (m->count - 1) / 2);
    }
}
static void range_after(const lane_mask_t *m, int mode, int *lo, int *hi) { /* A2413C */
    *hi = m->count - 1;
    if (m->first >= 0) {
        *lo = m->last < m->count - 1 ? m->last + 1 : m->count - 1;
    } else {
        *lo = fallback_lane(m, mode, (m->count + 1) >> 1);
    }
}
static void range_block(const lane_mask_t *m, int mode, int *lo, int *hi) { /* A241AC */
    if (m->first >= 0 && m->last >= 0) {
        *lo = m->first;
        *hi = m->last;
    } else {
        *lo = *hi = fallback_lane(m, mode, (m->count - 1) / 2);
    }
}

typedef struct {
    cp_exit_record_t *records;
    unsigned count;
    int overflow;
} out_t;
static void emit(out_t *o, long from, long direction, long to, int forced, int recommended,
                 unsigned kind) {
    const long byte_max = UINT8_MAX; /* record fields are bytes in the port */
    if (o->count >= CP_EXIT_RECORDS_CAPACITY || from < 0 || from > byte_max || direction < 0 ||
        direction > byte_max || to < 0 || to > byte_max || kind > (unsigned)byte_max) {
        o->overflow = 1;
        return;
    }
    cp_exit_record_t r = {(uint8_t)from,   (uint8_t)direction,   (uint8_t)to,
                          (uint8_t)forced, (uint8_t)recommended, (uint8_t)kind};
    o->records[o->count++] = r;
}

/* A2A320: part receiving the index-th surplus lane. */
static int surplus_part(unsigned index, int parts, int bias) {
    if (!parts) {
        return 0;
    }
    unsigned remainder = index % (2u * (unsigned)parts);
    int part = (int)(remainder >> 2);
    int mirrored = (remainder & 3u) <= 1 ? !bias : bias;
    return mirrored ? parts - 1 - part : part;
}
/* A2A418: share total lanes over parts, at least one each; empty when
 * total < parts or parts <= 0. */
static int distribute(int total, int parts, int bias, int *share, int capacity) {
    if (total < parts || parts <= 0) {
        return 0;
    }
    if (parts > capacity) {
        return -1;
    }
    for (int i = 0; i < parts; ++i) {
        share[i] = 1;
    }
    for (int i = 0; i < total - parts; ++i) {
        share[surplus_part((unsigned)i, parts, bias)] += 1;
    }
    return parts;
}

enum { SHARE_CAPACITY = 512 };
/* A2A774: one block of entrance lanes onto one block of exit lanes. */
static void block(out_t *o, int entrance_lo, int entrance_hi, int exit_lo, int exit_hi,
                  unsigned direction, unsigned kind, int bias) {
    int entrance = entrance_hi - entrance_lo + 1, exits = exit_hi - exit_lo + 1;
    int share[SHARE_CAPACITY];
    if (entrance <= exits) {
        int parts = distribute(exits, entrance, bias, share, SHARE_CAPACITY), to = exit_lo;
        if (parts < 0) {
            o->overflow = 1;
        }
        for (int i = 0; i < parts; ++i) {
            for (int k = 0; k < share[i]; ++k) {
                emit(o, entrance_lo + i, direction, to++, 0, 0, kind);
            }
        }
    } else {
        int parts = distribute(entrance, exits, bias, share, SHARE_CAPACITY), from = entrance_lo;
        if (parts < 0) {
            o->overflow = 1;
        }
        for (int j = 0; j < parts; ++j) {
            for (int k = 0; k < share[j]; ++k) {
                emit(o, from++, direction, exit_lo + j, 0, 0, kind);
            }
        }
    }
}

/* A2AA60: lanes before, inside and after the special block. */
static void special_layout(out_t *o, const lane_mask_t *entrance, const lane_mask_t *exits) {
    int a = entrance->shape, b = exits->shape, lo, hi, out_lo, out_hi;
    if (a == SHAPE_GAP || b == SHAPE_GAP) {
        return;
    }
    int forced = (b == SHAPE_ALL && a == SHAPE_EMPTY) || (a == SHAPE_ALL && b == SHAPE_EMPTY) ||
                 (b == SHAPE_EMPTY && a == SHAPE_EMPTY);
    if (has_before(entrance) || has_before(exits) || forced) {
        range_before(entrance, b, &lo, &hi);
        range_before(exits, a, &out_lo, &out_hi);
        block(o, lo, hi, out_lo, out_hi, CP_EXIT_RECORDS_SPECIAL_DIRECTION, CP_EXIT_KIND_ORDINARY,
              0);
    }
    if (non_empty(entrance) || non_empty(exits)) {
        range_block(entrance, b, &lo, &hi);
        range_block(exits, a, &out_lo, &out_hi);
        block(o, lo, hi, out_lo, out_hi, CP_EXIT_RECORDS_SPECIAL_DIRECTION, CP_EXIT_KIND_FLAGGED,
              1);
    }
    if (has_after(entrance) || has_after(exits) || forced) {
        range_after(entrance, b, &lo, &hi);
        range_after(exits, a, &out_lo, &out_hi);
        block(o, lo, hi, out_lo, out_hi, CP_EXIT_RECORDS_SPECIAL_DIRECTION, CP_EXIT_KIND_ORDINARY,
              1);
    }
}

/* 3FB5A8/3FB600: bits of the first lanes lanes of a mask object. */
static uint32_t copy_bits(const lane_mask_t *m, int lanes) {
    uint32_t bits = 0;
    for (int i = 0; i < lanes; ++i) {
        uint32_t bit = 1u << ((unsigned)i % MASK_BITS);
        bits = lane_set(m, i) ? bits | bit : bits & ~bit;
    }
    return bits;
}
/* 3FB3FC..3FB4D0: when one side has more than twice the lanes of the other,
 * the other side's mask takes its lane count (and, if empty, the first
 * lanes of the other side's bits) before A2AA60. */
static void special_masks(const cp_exit_junction_t *j, lane_mask_t *entrance, lane_mask_t *exits) {
    cp_exit_lane_mask_t a = j->special_entrance, b = j->special_exit;
    if (b.count > 2 * a.count) {
        lane_mask_t source = lane_mask(&a);
        a.mask = b.mask ? b.mask : copy_bits(&source, a.count);
        a.count = b.count;
    } else if (a.count > 2 * b.count) {
        lane_mask_t source = lane_mask(&b);
        b.mask = a.mask ? a.mask : copy_bits(&source, b.count);
        b.count = a.count;
    }
    *entrance = lane_mask(&a);
    *exits = lane_mask(&b);
}

/* 3FAA20: the two directions of the mask (bits 1..15), ascending. */
static int two_directions(uint16_t mask, unsigned *first, unsigned *second) {
    unsigned found[CP_EXIT_RECORDS_DIRECTION_SLOTS], n = 0;
    for (unsigned d = 1; d < CP_EXIT_RECORDS_DIRECTION_SLOTS; ++d) {
        if ((mask >> d) & 1u) {
            found[n++] = d;
        }
    }
    if (n != 2) {
        return 0;
    }
    *first = found[0];
    *second = found[1];
    return 1;
}

/* A2ACC4: entrance lanes split between direction second (exit lanes taken
 * first) and direction first. */
static void lane_split(out_t *o, int lanes, unsigned first_lanes, unsigned second_lanes,
                       unsigned first, unsigned second, int route_first, int bias, int reduced) {
    int substituted = 0;
    if (!first_lanes) {
        first_lanes = 1;
        substituted = 1;
    }
    if (!second_lanes) {
        second_lanes = 1;
        substituted = 1;
    }
    int total = (int)(first_lanes + second_lanes);
    if (!lanes || (substituted && reduced != 1)) {
        lanes = total;
    }
    int side = first_lanes > second_lanes ? 1 : first_lanes < second_lanes ? 0 : !bias;
    int share[SHARE_CAPACITY];
    if ((unsigned)lanes > (unsigned)total) {
        if (lanes > CP_EXIT_RECORDS_CAPACITY) { /* one record per entrance lane */
            o->overflow = 1;
            return;
        }
        int parts = distribute(lanes, total, side, share, SHARE_CAPACITY), from = 0;
        if (parts < 0) {
            o->overflow = 1;
        }
        for (int j = 0; j < parts; ++j) {
            for (int k = 0; k < share[j]; ++k) {
                if (second_lanes > (unsigned)j) {
                    emit(o, from++, second, j, 0, !route_first, CP_EXIT_KIND_ORDINARY);
                } else {
                    emit(o, from++, first, j - (int)second_lanes, 0, route_first,
                         CP_EXIT_KIND_ORDINARY);
                }
            }
        }
    } else {
        int parts = distribute(total, lanes, side, share, SHARE_CAPACITY), to = 0;
        if (parts < 0) {
            o->overflow = 1;
        }
        for (int i = 0; i < parts; ++i) {
            for (int k = 0; k < share[i]; ++k, ++to) {
                if (second_lanes > (unsigned)to) {
                    emit(o, i, second, to, 0, !route_first, CP_EXIT_KIND_ORDINARY);
                } else {
                    emit(o, i, first, to - (int)second_lanes, 0, route_first,
                         CP_EXIT_KIND_ORDINARY);
                }
            }
        }
    }
}

/* A2A36C: special entrance lanes, and on the route special exit lanes,
 * become flagged. */
static void mark_special(out_t *o, const lane_mask_t *entrance, const lane_mask_t *exits,
                         int route) {
    for (unsigned i = 0; i < o->count; ++i) {
        cp_exit_record_t *r = &o->records[i];
        int special = lane_set(entrance, r->from);
        if (route == r->direction) {
            special = special || lane_set(exits, r->to);
        }
        if (special) {
            r->kind = CP_EXIT_KIND_FLAGGED;
        }
    }
}

/* 3F9528: the first connection (entrance ascending, direction descending,
 * exit ascending) must reach exit lane 0. */
static int connections_start_at_zero(const cp_exit_junction_t *j) {
    if (j->connection_count <= 1) {
        return 1;
    }
    const cp_exit_connection_t *best = &j->connections[0];
    for (unsigned i = 1; i < j->connection_count; ++i) {
        const cp_exit_connection_t *c = &j->connections[i];
        if (best->from != c->from) {
            best = best->from > c->from ? c : best;
        } else if (best->direction != c->direction) {
            best = best->direction < c->direction ? c : best;
        } else if (c->to < best->to) {
            best = c;
        }
    }
    return best->to == 0;
}

/* 3FB0DC..3FB24C and A24FB8. */
static void connected(out_t *o, const cp_exit_junction_t *j, int special) {
    int infer = 0;
    if (special) {
        infer = 1;
        for (unsigned i = 0; i < j->connection_count; ++i) {
            if (j->connections[i].type == CP_EXIT_KIND_FLAGGED) {
                infer = 0;
                break;
            }
        }
    }
    lane_mask_t exits = lane_mask(&j->special_exit);
    int lo = INT_MAX, hi = INT_MIN;
    if (non_empty(&exits)) {
        range_block(&exits, SHAPE_ALL, &lo, &hi);
    }
    for (unsigned i = 0; i < j->connection_count; ++i) {
        const cp_exit_connection_t *c = &j->connections[i];
        int on_route = j->route == c->direction;
        unsigned kind = c->type <= CP_EXIT_RECORDS_TYPE_LIMIT ? c->type : CP_EXIT_KIND_ORDINARY;
        if (infer && on_route && c->to >= lo && c->to <= hi) {
            kind = CP_EXIT_KIND_FLAGGED;
        }
        emit(o, c->from, c->direction, c->to, c->forced, on_route, kind);
    }
    if (o->overflow || !o->count) {
        return;
    }
    cp_exit_model_sort_records(o->records, o->count);
    cp_exit_record_t head = o->records[0];
    for (unsigned to = 0; to < head.to; ++to) { /* exit lanes left of the first */
        emit(o, head.from, head.direction, to, head.forced, head.recommended, head.kind);
    }
}

int cp_exit_records_build(const cp_exit_junction_t *j, int lane_override, cp_exit_record_t *records,
                          unsigned *count) {
    out_t o = {records, 0, 0};
    int special = j->special[0] ? 1 : j->special[1];
    int result = CP_EXIT_RECORDS_DERIVED;
    *count = 0;
    if (j->connection_count > CP_EXIT_RECORDS_CONNECTION_CAPACITY) {
        return CP_EXIT_MODEL_CAPACITY;
    }
    int start = connections_start_at_zero(j);
    if (j->connection_count > 1 && !lane_override && start) {
        connected(&o, j, special);
        result = CP_EXIT_RECORDS_CONNECTED;
    } else if (special == 1) {
        lane_mask_t entrance, exits;
        special_masks(j, &entrance, &exits);
        special_layout(&o, &entrance, &exits);
    } else {
        unsigned first, second;
        if (two_directions(j->direction_mask, &first, &second)) {
            int lanes = lane_override > 0 ? lane_override : j->entrance_lanes;
            lane_split(&o, lanes, j->outgoing_lanes[first], j->outgoing_lanes[second], first,
                       second, j->route == (int)first, j->split_bias,
                       j->entrance_lanes != lane_override);
            lane_mask_t entrance = lane_mask(&j->special_entrance);
            lane_mask_t exits = lane_mask(&j->special_exit);
            mark_special(&o, &entrance, &exits, j->route);
        }
    }
    if (o.overflow) {
        return CP_EXIT_MODEL_CAPACITY;
    }
    *count = o.count;
    return result;
}
