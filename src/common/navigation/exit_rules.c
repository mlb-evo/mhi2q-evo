#include "exit_rules.h"
#include <string.h>

/* Saved validityrules.xml (sha256 898414d9...fa7a), general and reduced sets.
 * Order of fork/merge rows: exit road, other road; slots outer, middle, inner. */
const cp_exit_rules_t cp_exit_rules_table[CP_EXIT_RULES_SET_COUNT] = {
    {CP_EXIT_RULES_GENERAL,
     CP_EXIT_RULES_MANEUVER_FIRST,
     CP_EXIT_RULES_GEOMETRY_STANDARD,
     8,
     8,
     16,
     16,
     {{2, 2, 2}, {2, 2, 2}},
     {{2, 2, 2}, {2, 2, 2}},
     1,
     1,
     0,
     1,
     1,
     0,
     6,
     {{4, 8}, {4, 12}, {7, 8}, {7, 9}, {8, 9}, {8, 12}}},
    {CP_EXIT_RULES_GENERAL,
     CP_EXIT_RULES_MANEUVER_FIRST,
     CP_EXIT_RULES_GEOMETRY_BIFURCATION,
     8,
     8,
     16,
     16,
     {{2, 2, 2}, {2, 2, 2}},
     {{2, 2, 2}, {2, 2, 2}},
     1,
     1,
     0,
     1,
     1,
     0,
     1,
     {{7, 9}}},
    {CP_EXIT_RULES_GENERAL,
     CP_EXIT_RULES_MANEUVER_LINKED,
     CP_EXIT_RULES_GEOMETRY_STANDARD,
     4,
     4,
     8,
     8,
     {{0, 0, 0}, {0, 0, 0}},
     {{0, 0, 0}, {0, 0, 0}},
     1,
     0,
     0,
     0,
     1,
     0,
     1,
     {{7, 9}}},
    {CP_EXIT_RULES_GENERAL,
     CP_EXIT_RULES_MANEUVER_LINKED,
     CP_EXIT_RULES_GEOMETRY_BIFURCATION,
     4,
     4,
     8,
     8,
     {{0, 0, 0}, {0, 0, 0}},
     {{0, 0, 0}, {0, 0, 0}},
     1,
     0,
     0,
     0,
     1,
     0,
     1,
     {{7, 9}}},
    {CP_EXIT_RULES_REDUCED,
     CP_EXIT_RULES_MANEUVER_FIRST,
     CP_EXIT_RULES_GEOMETRY_STANDARD,
     3,
     3,
     6,
     6,
     {{2, 0, 0}, {0, 0, 0}},
     {{1, 0, 0}, {0, 0, 0}},
     1,
     1,
     0,
     1,
     0,
     0,
     3,
     {{7, 8}, {7, 9}, {8, 9}}},
    {CP_EXIT_RULES_REDUCED,
     CP_EXIT_RULES_MANEUVER_FIRST,
     CP_EXIT_RULES_GEOMETRY_BIFURCATION,
     3,
     3,
     6,
     6,
     {{2, 0, 0}, {0, 0, 0}},
     {{1, 0, 0}, {0, 0, 0}},
     1,
     1,
     0,
     1,
     0,
     0,
     1,
     {{7, 9}}},
    {CP_EXIT_RULES_REDUCED,
     CP_EXIT_RULES_MANEUVER_LINKED,
     CP_EXIT_RULES_GEOMETRY_STANDARD,
     2,
     2,
     3,
     3,
     {{0, 0, 0}, {0, 0, 0}},
     {{0, 0, 0}, {0, 0, 0}},
     0,
     0,
     0,
     0,
     0,
     0,
     1,
     {{7, 9}}},
    {CP_EXIT_RULES_REDUCED,
     CP_EXIT_RULES_MANEUVER_LINKED,
     CP_EXIT_RULES_GEOMETRY_BIFURCATION,
     2,
     2,
     3,
     3,
     {{0, 0, 0}, {0, 0, 0}},
     {{0, 0, 0}, {0, 0, 0}},
     0,
     0,
     0,
     0,
     0,
     0,
     1,
     {{7, 9}}},
};

/* Native code keeps lanes and directions as 32-bit values; -1 is "none". */
enum { NONE = -1, MASK_BITS = 16 };
typedef int marks_t[CP_EXIT_MODEL_RECORD_CAPACITY];

const cp_exit_rules_t *cp_exit_rules_find(unsigned rule_type, unsigned maneuver,
                                          unsigned geometry) {
    for (unsigned i = 0; i < CP_EXIT_RULES_SET_COUNT; ++i) {
        const cp_exit_rules_t *r = &cp_exit_rules_table[i];
        if (r->rule_type == rule_type && r->maneuver == maneuver && r->geometry == geometry) {
            return r;
        }
    }
    return NULL;
}

static int direction_at(const cp_exit_leg_t *leg, unsigned i) {
    return i < leg->direction_count ? leg->directions[i] : NONE;
}

/* A2532C: first and last record of a direction, or NONE. */
static void span(const cp_exit_leg_t *leg, int direction, int *first, int *last) {
    *first = *last = NONE;
    for (unsigned i = 0; i < leg->record_count; ++i) {
        if (leg->records[i].direction == direction) {
            if (*first == NONE) {
                *first = (int)i;
            }
            *last = (int)i;
        }
    }
}

/* A2574C: the record a direction keeps. */
static int reference(const cp_exit_leg_t *leg, int direction) {
    int first, last;
    span(leg, direction, &first, &last);
    if (direction != leg->recommended || first == NONE) {
        return first;
    }
    for (int i = first; i <= last; ++i) {
        if (leg->records[i].forced) {
            return i;
        }
    }
    for (int i = first; i <= last; ++i) {
        if (leg->records[i].recommended) {
            return i;
        }
    }
    return first;
}

/* A280C0: drops the marked records and closes the lane gaps they leave. */
static void remove_records(cp_exit_leg_t *leg, const marks_t marked) {
    cp_exit_record_t kept[CP_EXIT_MODEL_RECORD_CAPACITY];
    unsigned count = leg->record_count, n = 0;
    int from_shift = 0, to_shift = 0, last_from = 0, last_direction = 0, last_to = 0;
    for (unsigned i = 0; i < count; ++i) {
        const cp_exit_record_t *r = &leg->records[i];
        if (!marked[i]) {
            cp_exit_record_t x = *r;
            x.from = (uint8_t)(r->from - from_shift);
            x.to = (uint8_t)(r->to - to_shift);
            kept[n++] = x;
            last_from = x.from;
            last_direction = x.direction;
            last_to = x.to;
        } else if (i + 1 < count) {
            const cp_exit_record_t *next = &leg->records[i + 1];
            to_shift = next->to;
            if (i == 0) {
                from_shift = next->from;
            } else {
                if (last_direction == r->direction) {
                    to_shift = next->to - last_to;
                    if (to_shift) {
                        --to_shift;
                    }
                }
                from_shift = next->from - last_from;
                if (from_shift) {
                    --from_shift;
                }
            }
        }
        if (i + 1 < count && r->direction != leg->records[i + 1].direction) {
            to_shift = 0;
        }
    }
    memcpy(leg->records, kept, n * sizeof(kept[0]));
    leg->record_count = n;
}

/* A29778 (fork) and A28FF4 (merge): per entrance lane (fork) or exit lane
 * (merge) of a direction, keeps at most limit + 1 of its records. */
static void limit_branches(cp_exit_leg_t *leg, int direction, const cp_exit_rules_t *rules,
                           int fork) {
    int first, last;
    span(leg, direction, &first, &last);
    if (first == NONE) {
        return;
    }
#define LANE(r) (fork ? (int)(r).from : (int)(r).to)
    int low = LANE(leg->records[first]), high = LANE(leg->records[last]);
#undef LANE
    if (low > high) {
        return;
    }
    int is_first = direction == direction_at(leg, 0);
    int road = direction == leg->recommended ? CP_EXIT_RULES_EXIT : CP_EXIT_RULES_OTHER;
    const uint8_t *slots = fork ? rules->fork[road] : rules->merge[road];
    /* Slot 41 (0x2F7E54): limits of the last, middle and first lane groups. */
    unsigned last_limit = slots[is_first ? CP_EXIT_RULES_OUTER : CP_EXIT_RULES_INNER];
    unsigned middle_limit = slots[CP_EXIT_RULES_MIDDLE];
    unsigned first_limit = slots[is_first ? CP_EXIT_RULES_INNER : CP_EXIT_RULES_OUTER];
    int keep = reference(leg, direction);
    /* Native code sizes its group vector with high - low empty groups, then
     * appends one group per lane: limits count those leading empty groups. */
    unsigned empty = (unsigned)(high - low), groups = 2 * empty + 1;
    marks_t marked = {0};
    for (unsigned k = empty; k < groups; ++k) {
        int lane = low + (int)(k - empty), begin = NONE, end = NONE;
        unsigned size = 0;
        for (int i = first; i <= last; ++i) {
            const cp_exit_record_t *r = &leg->records[i];
            if ((fork ? r->from : r->to) == lane) {
                if (begin == NONE) {
                    begin = i;
                }
                end = i;
                ++size;
            }
        }
        unsigned limit = middle_limit;
        if (k == 0) {
            limit = first_limit;
        }
        if (k == groups - 1) {
            limit = last_limit;
        }
        if (fork && k == 0 && groups == 1) {
            limit = last_limit + first_limit;
        }
        ++limit;
        if (limit >= size) {
            continue;
        }
        unsigned removed = 0;
        for (int i = begin; i <= end; ++i) {
            if (i != keep && limit < size - removed) {
                marked[i] = 1;
                ++removed;
            }
        }
    }
    remove_records(leg, marked);
}

/* A294B0: without middle-lane splits, an entrance lane shared by adjacent
 * directions keeps only one of its two records. */
static void split_middle_lanes(cp_exit_leg_t *leg, const cp_exit_rules_t *rules) {
    if (rules->middle_lane_split || leg->direction_count <= 1) {
        return;
    }
    for (unsigned k = 1; k < leg->direction_count; ++k) {
        int a = direction_at(leg, k - 1), b = direction_at(leg, k);
        int a_first, a_last, b_first, b_last;
        span(leg, a, &a_first, &a_last);
        span(leg, b, &b_first, &b_last);
        if (a_first == NONE || b_last == NONE ||
            leg->records[b_last].from != leg->records[a_first].from) {
            continue;
        }
        int a_recommended = leg->recommended == a;
        int a_ref = reference(leg, a), b_ref = reference(leg, b);
        int a_ok = a_first != a_last;
        if (a_recommended && a_ok) {
            a_ok = a_ref != a_first;
        }
        int b_ok = b_last != b_first;
        if (leg->recommended == b && b_ok) {
            b_ok = b_ref != b_last;
        }
        int index = NONE;
        if (a_recommended) {
            index = b_ok ? b_last : a_ok ? a_first : NONE;
        } else {
            index = a_ok ? a_first : b_ok ? b_last : NONE;
        }
        if (index != NONE) {
            marks_t marked = {0};
            marked[index] = 1;
            remove_records(leg, marked);
        }
    }
}

/* A29C5C. */
static void limit_all_branches(cp_exit_leg_t *leg, const cp_exit_rules_t *rules) {
    if (leg->extra_count || !leg->direction_count) {
        return;
    }
    for (unsigned k = 0; k < leg->direction_count; ++k) {
        limit_branches(leg, leg->directions[k], rules, 1);
        limit_branches(leg, leg->directions[k], rules, 0);
    }
    if (leg->direction_count > 1) {
        split_middle_lanes(leg, rules);
    }
}

static unsigned add_unique(int *list, unsigned n, int value) {
    unsigned i = 0;
    while (i < n && list[i] < value) {
        ++i;
    }
    if (i < n && list[i] == value) {
        return n;
    }
    memmove(&list[i + 1], &list[i], (n - i) * sizeof(list[0]));
    list[i] = value;
    return n + 1;
}
static int contains(const int *list, unsigned n, int value) {
    for (unsigned i = 0; i < n; ++i) {
        if (list[i] == value) {
            return 1;
        }
    }
    return 0;
}

/* A26FD4: lanes of a sorted unique list to drop to reach limit, taken from
 * the middle of the list (from index limit / 2), keeping the reference lane. */
static unsigned trim_window(const int *lanes, unsigned n, unsigned limit, int keep, int *out) {
    unsigned count = 0;
    if (limit >= n) {
        return 0;
    }
    unsigned half = limit >> 1, stop = half + n - limit;
    int skipped = 0;
    for (unsigned i = half; i <= stop && i < n; ++i) {
        if (i == stop && !skipped) {
            break;
        }
        if (lanes[i] == keep) {
            skipped = 1;
        } else {
            out[count++] = lanes[i];
        }
    }
    return count;
}

/* A28998: limits the entrance and exit lanes of one direction. */
static void limit_direction_lanes(cp_exit_leg_t *leg, int direction, unsigned limit) {
    int first, last, from[CP_EXIT_MODEL_RECORD_CAPACITY], to[CP_EXIT_MODEL_RECORD_CAPACITY];
    int drop_from[CP_EXIT_MODEL_RECORD_CAPACITY], drop_to[CP_EXIT_MODEL_RECORD_CAPACITY];
    unsigned nf = 0, nt = 0;
    span(leg, direction, &first, &last);
    if (first == NONE) {
        return;
    }
    for (int i = first; i <= last; ++i) {
        nf = add_unique(from, nf, leg->records[i].from);
        nt = add_unique(to, nt, leg->records[i].to);
    }
    int keep = reference(leg, direction);
    unsigned df = trim_window(from, nf, limit, leg->records[keep].from, drop_from);
    unsigned dt = trim_window(to, nt, limit, leg->records[keep].to, drop_to);
    marks_t marked = {0};
    for (int i = first; i <= last; ++i) {
        marked[i] = contains(drop_from, df, leg->records[i].from) ||
                    contains(drop_to, dt, leg->records[i].to);
    }
    remove_records(leg, marked);
}

/* A283CC: limits the entrance lanes of the leg. */
static void limit_entrance(cp_exit_leg_t *leg, unsigned limit) {
    if (!leg->record_count) {
        return;
    }
    unsigned lanes = leg->records[leg->record_count - 1].from + 1u;
    if (limit >= lanes) {
        return;
    }
    int candidates[CP_EXIT_MODEL_RECORD_CAPACITY];
    unsigned k = 0;
    for (unsigned d = 0; d < leg->direction_count; ++d) {
        int first, last, keep = reference(leg, leg->directions[d]);
        span(leg, leg->directions[d], &first, &last);
        if (first == NONE) {
            continue;
        }
        for (int i = first; i <= last; ++i) {
            if (leg->records[i].from != leg->records[keep].from) {
                k = add_unique(candidates, k, leg->records[i].from);
            }
        }
    }
    unsigned begin = 0, end = k;
    if (limit > lanes - k) {
        begin = (limit - (lanes - k)) >> 1;
        end = begin + lanes - limit;
    }
    marks_t marked = {0};
    for (unsigned i = 0; i < leg->record_count; ++i) {
        marked[i] = contains(&candidates[begin], end - begin, leg->records[i].from);
    }
    remove_records(leg, marked);
    if (leg->record_count && limit < leg->records[leg->record_count - 1].from + 1u) {
        for (unsigned i = 0; i < leg->record_count; ++i) {
            if (leg->records[i].from > limit - 1) {
                leg->records[i].from = (uint8_t)(limit - 1);
            }
        }
    }
}

/* A28F28. */
static void limit_lanes(cp_exit_leg_t *leg, const cp_exit_rules_t *rules) {
    if (leg->extra_count) {
        return;
    }
    for (unsigned k = 0; k < leg->direction_count; ++k) {
        int d = leg->directions[k];
        limit_direction_lanes(
            leg, d, d == leg->recommended ? rules->lanes_exit_road : rules->lanes_other_road);
    }
    limit_entrance(leg, rules->entrance_lanes);
}

static unsigned distance(unsigned a, unsigned b) {
    return a < b ? b - a : a - b;
}

/* Slot 42 (0x2F8900): the configured combination closest to a direction pair. */
static const uint8_t *match_combination(const cp_exit_rules_t *rules, const unsigned pair[2],
                                        int first_recommended) {
    for (unsigned i = 0; i < rules->combination_count; ++i) {
        if (rules->combinations[i][0] == pair[0] && rules->combinations[i][1] == pair[1]) {
            return rules->combinations[i];
        }
    }
    unsigned hi = pair[0] > pair[1] ? pair[0] : pair[1];
    unsigned lo = pair[0] > pair[1] ? pair[1] : pair[0];
    unsigned best = 0, best_score = UINT32_MAX, best_lo = pair[0];
    for (unsigned i = 0; i < rules->combination_count; ++i) {
        const uint8_t *c = rules->combinations[i];
        unsigned c_hi = c[0] > c[1] ? c[0] : c[1], c_lo = c[0] > c[1] ? c[1] : c[0];
        unsigned low = distance(lo, c_lo), high = distance(hi, c_hi);
        unsigned score = (first_recommended ? 3 * low + 2 * high : 2 * low + 3 * high) +
                         distance(c_hi - c_lo, hi - lo);
        if (score < best_score || (score == best_score && c_lo < best_lo)) {
            best_score = score;
            best_lo = c_lo;
            best = i;
        }
    }
    return rules->combinations[best];
}

static void map_direction(cp_exit_record_t *r, const unsigned old[2], const int mapped[2]) {
    if (r->direction == old[0]) {
        r->direction = (uint8_t)mapped[0];
    } else if (r->direction == old[1]) {
        r->direction = (uint8_t)mapped[1];
    }
}

/* A29E54: replaces a two-direction pair with its configured combination. */
static void combine_exits(cp_exit_leg_t *leg, const cp_exit_rules_t *rules) {
    if (leg->direction_count != CP_EXIT_RULES_COMBINATION_SIZE || !rules->combination_count) {
        return;
    }
    unsigned old[2] = {leg->directions[0], leg->directions[1]};
    int first_recommended = leg->recommended == (int)old[0];
    const uint8_t *c = match_combination(rules, old, first_recommended);
    unsigned lo = c[0] < c[1] ? c[0] : c[1], hi = c[0] < c[1] ? c[1] : c[0];
    leg->recommended = (int)(first_recommended ? lo : hi);
    unsigned mask = (1u | 1u << c[0] | 1u << c[1]) & 0xFFFFu;
    int mapped[2] = {NONE, NONE};
    unsigned n = 0;
    for (unsigned bit = 1; bit < MASK_BITS; ++bit) {
        if (mask & 1u << bit) {
            if (n < 2) {
                mapped[n] = (int)bit;
            }
            ++n;
        }
    }
    for (unsigned i = 0; i < leg->record_count; ++i) {
        map_direction(&leg->records[i], old, mapped);
    }
    for (unsigned i = 0; i < leg->extra_count; ++i) {
        map_direction(&leg->extras[i], old, mapped);
    }
    leg->direction_count = n < 2 ? n : 2;
    for (unsigned i = 0; i < leg->direction_count; ++i) {
        leg->directions[i] = (uint8_t)mapped[i];
    }
    leg->route = NONE;
}

/* A26378. */
static void side_roads(cp_exit_leg_t *leg, const cp_exit_rules_t *rules) {
    int first = direction_at(leg, 0);
    int last = leg->direction_count ? leg->directions[leg->direction_count - 1] : NONE;
    if (leg->header & CP_EXIT_HEADER_BIT1) {
        int allowed = first == leg->recommended ? rules->side_road_exit : rules->side_road_main;
        if (!allowed) {
            leg->header &= (uint8_t)~CP_EXIT_HEADER_BIT1;
        }
    }
    if (leg->header & CP_EXIT_HEADER_BIT2) {
        int allowed = last == leg->recommended ? rules->side_road_exit : rules->side_road_main;
        if (!allowed) {
            leg->header &= (uint8_t)~CP_EXIT_HEADER_BIT2;
        }
    }
}

/* A253D8: without recommended lanes, forced lanes become recommended. */
static void unforce(cp_exit_record_t *list, unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        if (list[i].forced) {
            list[i].forced = 0;
            list[i].recommended = 1;
        }
    }
}

/* A2A1D0. */
static void apply_leg(cp_exit_leg_t *leg, const cp_exit_rules_t *rules) {
    limit_all_branches(leg, rules);
    combine_exits(leg, rules);
    limit_lanes(leg, rules);
    side_roads(leg, rules);
    if (!rules->recommended_lanes) {
        unforce(leg->records, leg->record_count);
        unforce(leg->extras, leg->extra_count);
    }
    if (!rules->hov_lanes) { /* A25468 */
        for (unsigned i = 0; i < leg->record_count; ++i) {
            if (leg->records[i].kind == CP_EXIT_KIND_FLAGGED) {
                leg->records[i].kind = CP_EXIT_KIND_ORDINARY;
            }
        }
    }
}

static unsigned geometry(const cp_exit_leg_t *leg) {
    return leg->direction_count == 2 && leg->directions[0] == CP_EXIT_RULES_BIFURCATION_FIRST &&
                   leg->directions[1] == CP_EXIT_RULES_BIFURCATION_LAST
               ? CP_EXIT_RULES_GEOMETRY_BIFURCATION
               : CP_EXIT_RULES_GEOMETRY_STANDARD;
}

/* A252A8: exit lanes of the recommended direction. */
static unsigned recommended_exit_lanes(const cp_exit_leg_t *leg) {
    int first, last;
    span(leg, leg->recommended, &first, &last);
    if (first == NONE) {
        return 0;
    }
    return (unsigned)(leg->records[last].to + 1 - leg->records[first].to);
}

int cp_exit_rules_apply(cp_exit_model_t *m, unsigned rule_type) {
    cp_exit_leg_t *leg = &m->legs[0];
    if (!leg->record_count) {
        return m->result;
    }
    const cp_exit_rules_t *first =
        cp_exit_rules_find(rule_type, CP_EXIT_RULES_MANEUVER_FIRST, geometry(leg));
    if (!first) {
        return m->result;
    }
    if (m->leg_count < CP_EXIT_MODEL_LEG_CAPACITY) {
        apply_leg(leg, first);
        return m->result;
    }
    cp_exit_leg_t *next = &m->legs[1];
    const cp_exit_rules_t *linked =
        cp_exit_rules_find(rule_type, CP_EXIT_RULES_MANEUVER_LINKED, geometry(next));
    if (!linked) {
        return m->result;
    }
    apply_leg(leg, first);
    apply_leg(next, linked);
    unsigned entrance = next->record_count ? next->records[next->record_count - 1].from + 1u : 0;
    if (recommended_exit_lanes(leg) != entrance) {
        m->result = CP_EXIT_RULES_LINK_MISMATCH;
    }
    return m->result;
}
