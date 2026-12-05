#include "exit_model.h"
#include <stdio.h>
#include <string.h>

/* Native position constants: leg 0 starts at 0 (136AC04); marking events sit
 * half a lane to one side; middle-fork correction is one lane, halved. */
static const float ORIGIN = 0.0f, HALF = 0.5f, LANE = 1.0f;

static void reset_leg(cp_exit_leg_t *leg) {
    memset(leg, 0, sizeof(*leg));
    leg->header = CP_EXIT_HEADER_DEFAULT;
    leg->recommended = -1;
    leg->route = -1;
}
void cp_exit_model_init(cp_exit_model_t *m) {
    memset(m, 0, sizeof(*m));
    m->leg_count = 1;
    reset_leg(&m->legs[0]);
}
static int fail(cp_exit_model_t *m, int result) {
    cp_exit_model_init(m);
    m->result = result;
    return result;
}
static int push(cp_exit_record_t *list, unsigned *count, unsigned capacity,
                const cp_exit_record_t *r) {
    if (*count >= capacity) {
        return CP_EXIT_MODEL_CAPACITY;
    }
    list[(*count)++] = *r;
    return CP_EXIT_MODEL_OK;
}
static cp_exit_record_t linked(const cp_exit_record_t *r, uint8_t direction, uint8_t to) {
    cp_exit_record_t next = *r;
    next.from = r->to;
    next.direction = direction;
    next.to = to;
    return next;
}
static void open_second(cp_exit_model_t *m) {
    if (m->leg_count < CP_EXIT_MODEL_LEG_CAPACITY) {
        reset_leg(&m->legs[1]);
        m->leg_count = CP_EXIT_MODEL_LEG_CAPACITY;
    }
}
int cp_exit_model_add(cp_exit_model_t *m, const cp_exit_record_t *r) {
    cp_exit_leg_t *leg = &m->legs[0];
    return push(leg->records, &leg->record_count, CP_EXIT_MODEL_RECORD_CAPACITY, r);
}
int cp_exit_model_add_linked(cp_exit_model_t *m, const cp_exit_record_t *r, uint8_t direction,
                             uint8_t to) {
    cp_exit_leg_t *first = &m->legs[0];
    if (first->route < 0) {
        first->route = r->direction;
    } else if (first->route != r->direction) {
        return CP_EXIT_MODEL_LINK_MISMATCH;
    }
    open_second(m);
    cp_exit_record_t next = linked(r, direction, to);
    int result = push(first->records, &first->record_count, CP_EXIT_MODEL_RECORD_CAPACITY, r);
    return result != CP_EXIT_MODEL_OK ? result
                                      : push(m->legs[1].records, &m->legs[1].record_count,
                                             CP_EXIT_MODEL_RECORD_CAPACITY, &next);
}
int cp_exit_model_add_extra(cp_exit_model_t *m, const cp_exit_record_t *r) {
    cp_exit_leg_t *leg = &m->legs[0];
    return push(leg->extras, &leg->extra_count, CP_EXIT_MODEL_EXTRA_CAPACITY, r);
}
int cp_exit_model_add_extra_linked(cp_exit_model_t *m, const cp_exit_record_t *r, uint8_t direction,
                                   uint8_t to) {
    /* Native A27FB0 dereferences the missing second descriptor. */
    if (m->leg_count < CP_EXIT_MODEL_LEG_CAPACITY) {
        return CP_EXIT_MODEL_UNSUPPORTED;
    }
    cp_exit_record_t next = linked(r, direction, to);
    int result = cp_exit_model_add_extra(m, r);
    return result != CP_EXIT_MODEL_OK ? result
                                      : push(m->legs[1].extras, &m->legs[1].extra_count,
                                             CP_EXIT_MODEL_EXTRA_CAPACITY, &next);
}

/* A2714C: direction set (at most two), forced lanes are recommended, first
 * recommended direction; directions are listed in ascending order. */
static int classify(cp_exit_leg_t *leg) {
    uint8_t unique[CP_EXIT_MODEL_RECORD_CAPACITY];
    unsigned count = 0, mask = 1;
    for (unsigned i = 0; i < leg->record_count; ++i) {
        unsigned j = 0;
        while (j < count && unique[j] != leg->records[i].direction) {
            ++j;
        }
        if (j == count) {
            unique[count++] = leg->records[i].direction;
        }
    }
    int recommended = -1;
    for (unsigned i = 0; i < leg->record_count; ++i) {
        cp_exit_record_t *r = &leg->records[i];
        if (r->forced) {
            r->recommended = 1;
        }
        if (r->recommended && recommended < 0) {
            recommended = r->direction;
        }
    }
    if (count > CP_EXIT_MODEL_DIRECTION_CAPACITY) {
        return CP_EXIT_MODEL_DIRECTIONS;
    }
    for (unsigned j = 0; j < count; ++j) {
        if (unique[j] < CP_EXIT_MODEL_DIRECTION_LIMIT) {
            mask |= 1u << unique[j];
        }
    }
    leg->direction_count = 0;
    for (unsigned d = 1; d < CP_EXIT_MODEL_DIRECTION_LIMIT; ++d) {
        if (mask & (1u << d)) {
            leg->directions[leg->direction_count++] = (uint8_t)d;
        }
    }
    leg->recommended = recommended;
    return CP_EXIT_MODEL_OK;
}
/* A242A4: entrance lane ascending, direction descending, exit lane and flags
 * ascending (kind is not compared). */
static int record_less(const cp_exit_record_t *a, const cp_exit_record_t *b) {
    if (a->from != b->from) {
        return a->from < b->from;
    }
    if (a->direction != b->direction) {
        return a->direction > b->direction;
    }
    if (a->to != b->to) {
        return a->to < b->to;
    }
    if (a->forced != b->forced) {
        return a->forced < b->forced;
    }
    return a->recommended < b->recommended;
}
static int same_connection(const cp_exit_record_t *a, const cp_exit_record_t *b) {
    return a->from == b->from && a->direction == b->direction && a->to == b->to;
}
/* The native std::sort (STLport/SGI introsort, A25E9C/A25D38), reproduced
 * step for step: it is not stable, and records equal under record_less but
 * of different kind keep the order this algorithm leaves them in. */
enum { SORT_THRESHOLD = 16 };
typedef cp_exit_record_t rec_t;
static void unguarded_linear_insert(rec_t *last, rec_t value) {
    rec_t *next = last - 1;
    while (record_less(&value, next)) {
        *last = *next;
        last = next--;
    }
    *last = value;
}
static void insertion_sort(rec_t *first, rec_t *last) {
    if (first == last) {
        return;
    }
    for (rec_t *i = first + 1; i != last; ++i) {
        rec_t value = *i;
        if (record_less(&value, first)) {
            memmove(first + 1, first, (size_t)(i - first) * sizeof(*first));
            *first = value;
        } else {
            unguarded_linear_insert(i, value);
        }
    }
}
static void push_heap(rec_t *first, ptrdiff_t hole, ptrdiff_t top, rec_t value) {
    ptrdiff_t parent = (hole - 1) / 2;
    while (hole > top && record_less(&first[parent], &value)) {
        first[hole] = first[parent];
        hole = parent;
        parent = (hole - 1) / 2;
    }
    first[hole] = value;
}
static void adjust_heap(rec_t *first, ptrdiff_t hole, ptrdiff_t len, rec_t value) {
    ptrdiff_t top = hole, child = 2 * hole + 2;
    while (child < len) {
        if (record_less(&first[child], &first[child - 1])) {
            --child;
        }
        first[hole] = first[child];
        hole = child;
        child = 2 * (child + 1);
    }
    if (child == len) {
        first[hole] = first[child - 1];
        hole = child - 1;
    }
    push_heap(first, hole, top, value);
}
static void heap_sort(rec_t *first, rec_t *last) {
    ptrdiff_t len = last - first;
    if (len >= 2) {
        for (ptrdiff_t parent = (len - 2) / 2;; --parent) {
            adjust_heap(first, parent, len, first[parent]);
            if (!parent) {
                break;
            }
        }
    }
    for (; last - first > 1; --last) {
        rec_t value = last[-1];
        last[-1] = *first;
        adjust_heap(first, 0, last - 1 - first, value);
    }
}
static const rec_t *median(const rec_t *a, const rec_t *b, const rec_t *c) {
    if (record_less(a, b)) {
        return record_less(b, c) ? b : record_less(a, c) ? c : a;
    }
    return record_less(a, c) ? a : record_less(b, c) ? c : b;
}
static rec_t *unguarded_partition(rec_t *first, rec_t *last, rec_t pivot) {
    for (;;) {
        while (record_less(first, &pivot)) {
            ++first;
        }
        --last;
        while (record_less(&pivot, last)) {
            --last;
        }
        if (!(first < last)) {
            return first;
        }
        rec_t t = *first;
        *first = *last;
        *last = t;
        ++first;
    }
}
static void introsort_loop(rec_t *first, rec_t *last, int depth) {
    while (last - first > SORT_THRESHOLD) {
        if (!depth) {
            heap_sort(first, last);
            return;
        }
        --depth;
        rec_t pivot = *median(first, first + (last - first) / 2, last - 1);
        rec_t *cut = unguarded_partition(first, last, pivot);
        introsort_loop(cut, last, depth);
        last = cut;
    }
}
static void native_sort(rec_t *first, rec_t *last) {
    int depth = 0;
    for (ptrdiff_t n = last - first; n > 1; n >>= 1) {
        ++depth;
    }
    introsort_loop(first, last, 2 * depth);
    if (last - first > SORT_THRESHOLD) {
        insertion_sort(first, first + SORT_THRESHOLD);
        for (rec_t *i = first + SORT_THRESHOLD; i != last; ++i) {
            unguarded_linear_insert(i, *i);
        }
    } else {
        insertion_sort(first, last);
    }
}
void cp_exit_model_sort_records(cp_exit_record_t *records, unsigned count) {
    native_sort(records, records + count);
}
/* A2765C: sort, then keep the last record of each equal connection. */
static void sort_unique(cp_exit_leg_t *leg) {
    cp_exit_record_t *r = leg->records;
    unsigned n = leg->record_count, kept = 0;
    if (n <= 1) {
        return;
    }
    native_sort(r, r + n);
    for (unsigned i = 0; i < n; ++i) {
        if (i + 1 < n && same_connection(&r[i], &r[i + 1])) {
            continue;
        }
        r[kept++] = r[i];
    }
    leg->record_count = kept;
}
/* A2532C: first/last record index of a direction, -1 when absent. */
static void direction_span(const cp_exit_leg_t *leg, unsigned direction, int *first, int *last) {
    *first = *last = -1;
    for (unsigned i = 0; i < leg->record_count; ++i) {
        if (leg->records[i].direction == direction) {
            if (*first < 0) {
                *first = (int)i;
            }
            *last = (int)i;
        }
    }
}
/* A26450: connectivity rules of one sorted leg. */
static int validate(const cp_exit_leg_t *leg) {
    const cp_exit_record_t *r = leg->records;
    unsigned n = leg->record_count;
    if (!n) {
        return CP_EXIT_MODEL_EMPTY;
    }
    if (r[0].from) {
        return CP_EXIT_MODEL_ENTRANCE_GAP;
    }
    if (r[0].to) {
        return CP_EXIT_MODEL_EXIT_GAP;
    }
    for (unsigned i = 1; i < n; ++i) {
        if (record_less(&r[i], &r[i - 1]) == record_less(&r[i - 1], &r[i])) {
            return CP_EXIT_MODEL_DUPLICATE;
        }
        if ((int)r[i].from - (int)r[i - 1].from > 1) {
            return CP_EXIT_MODEL_ENTRANCE_GAP;
        }
        if ((int)r[i].direction - (int)r[i - 1].direction > 0) {
            return CP_EXIT_MODEL_CROSSING;
        }
    }
    for (unsigned k = 0; k < leg->direction_count; ++k) {
        int first, last;
        direction_span(leg, leg->directions[k], &first, &last);
        if (r[first].to) {
            return CP_EXIT_MODEL_EXIT_GAP;
        }
        for (int i = first + 1; i <= last; ++i) {
            if ((uint32_t)r[i].to - (uint32_t)r[i - 1].to > 1u) {
                return CP_EXIT_MODEL_EXIT_GAP;
            }
        }
    }
    return CP_EXIT_MODEL_OK;
}

static cp_exit_row_t default_row(void) {
    cp_exit_row_t row;
    memset(&row, 0, sizeof(row));
    row.first = row.last = -1;
    return row;
}
/* 1368E08: a row forking from (same entrance) or merging into (same exit)
 * its neighbour towards the middle row tapers with the given code. */
static void width_rule(cp_exit_row_t *row, const cp_exit_row_t *neighbour, unsigned code) {
    row->entrance_width = row->outgoing_width = CP_EXIT_WIDTH_FIXED;
    if (row->first == neighbour->first) {
        if (row->last != neighbour->last) {
            row->entrance_width = code;
        }
    } else if (row->last == neighbour->last) {
        row->outgoing_width = code;
    }
}
/* 136A468: rows, lane positions, edge fork flags, width rules and extras. */
static int prepare(const cp_exit_leg_t *leg, cp_exit_prepared_t *p, float start, int shifted) {
    unsigned n = leg->record_count;
    cp_exit_row_t *rows = p->rows;
    int offset = -1;
    p->row_count = n;
    for (unsigned i = 0; i < n; ++i) {
        const cp_exit_record_t *r = &leg->records[i];
        if (i && r->direction != leg->records[i - 1].direction) {
            offset = rows[i - 1].last;
        }
        rows[i] = default_row();
        rows[i].first = r->from;
        rows[i].last = r->to + 1 + offset;
        rows[i].direction = r->direction;
        rows[i].kind = r->kind;
    }
    const int head_entrance = rows[0].first, head_exit = rows[0].last;
    const int tail_entrance = rows[n - 1].first, tail_exit = rows[n - 1].last;
    int entrance_adjust = 0, outgoing_adjust = 0;
    for (unsigned j = 0; j + 1 < n; ++j) {
        cp_exit_row_t *row = &rows[j];
        const cp_exit_row_t *next = &rows[j + 1];
        if (row->first == head_entrance && next->first == head_entrance &&
            next->last != row->last) {
            --outgoing_adjust;
            if (head_entrance != tail_entrance) {
                row->fork_first = 1;
            }
        }
        if (row->last == head_exit && row->first != next->first && next->last == head_exit) {
            --entrance_adjust;
        }
    }
    for (unsigned j = 1; j < n; ++j) {
        cp_exit_row_t *row = &rows[j];
        const cp_exit_row_t *previous = &rows[j - 1];
        if (row->first == tail_entrance && previous->first == tail_entrance &&
            previous->last != row->last) {
            ++outgoing_adjust;
            if (tail_entrance != head_entrance) {
                row->fork_last = 1;
            }
        }
        if (row->last == tail_exit && previous->first != row->first &&
            previous->last == tail_exit) {
            ++entrance_adjust;
        }
    }
    float entrance = (float)tail_entrance * HALF, outgoing = entrance;
    if (tail_entrance != tail_exit) {
        outgoing = (float)(entrance_adjust + tail_exit - outgoing_adjust) * HALF;
    }
    if (shifted) {
        outgoing = outgoing - entrance;
        entrance = start;
        outgoing = start + outgoing;
    }
    for (unsigned i = 0; i < n; ++i) {
        rows[i].entrance = entrance - (float)rows[i].first;
        rows[i].outgoing = outgoing - (float)rows[i].last;
    }
    unsigned middle = n >> 1;
    for (unsigned k = middle; k-- > 0;) {
        width_rule(&rows[k], &rows[k + 1], CP_EXIT_WIDTH_TOWARD_FIRST);
    }
    for (unsigned k = middle + 1; k < n; ++k) {
        width_rule(&rows[k], &rows[k - 1], CP_EXIT_WIDTH_TOWARD_LAST);
    }
    p->extra_count = leg->extra_count;
    for (unsigned i = 0; i < leg->extra_count; ++i) {
        const cp_exit_record_t *e = &leg->extras[i];
        int first, last;
        direction_span(leg, e->direction, &first, &last);
        if (first < 0) {
            /* Native code indexes before the row vector. */
            return CP_EXIT_MODEL_UNSUPPORTED;
        }
        unsigned base = first ? (unsigned)rows[first - 1].last + 1u : 0u;
        cp_exit_row_t *row = &p->extras[i];
        *row = default_row();
        row->first = e->from;
        row->last = (int)(base + e->to);
        row->entrance = entrance - (float)(unsigned)e->from;
        row->outgoing = outgoing - (float)(base + e->to);
        row->direction = e->direction;
        row->kind = e->kind;
    }
    return CP_EXIT_MODEL_OK;
}
/* 13690E8: the second maneuver starts at the outgoing position of the first
 * leg-0 row on the route direction, or at the origin. */
static float linked_start(const cp_exit_model_t *m) {
    const cp_exit_leg_t *leg = &m->legs[0];
    unsigned i = 0;
    while (i < leg->record_count && (int)leg->records[i].direction != leg->route) {
        ++i;
    }
    return i < m->prepared[0].row_count ? m->prepared[0].rows[i].outgoing : ORIGIN;
}
static int add_event(cp_exit_prepared_t *p, float position, int first, int last, int style,
                     unsigned row) {
    if (p->event_count >= CP_EXIT_MODEL_EVENT_CAPACITY) {
        return 0;
    }
    cp_exit_event_t *e = &p->events[p->event_count++];
    e->position = position;
    e->first_stage = first;
    e->last_stage = last;
    e->style = style;
    e->row = (int)row;
    return 1;
}
/* 1369098 */
static int direction_changes(const cp_exit_prepared_t *p, unsigned j) {
    return j + 1 < p->row_count && p->rows[j].direction != p->rows[j + 1].direction;
}
/* 1369A6C: boundary between adjacent rows. */
static void boundary_events(const cp_exit_leg_t *leg, unsigned index, cp_exit_prepared_t *p) {
    for (unsigned j = 0; j + 1 < p->row_count; ++j) {
        const cp_exit_row_t *a = &p->rows[j], *b = &p->rows[j + 1];
        int style = CP_EXIT_STYLE_LANE, stage = CP_EXIT_STAGE_END, kind_events = 0;
        int fork = a->first == b->first && a->last != b->last ? CP_EXIT_STAGE_OUTGOING
                                                              : CP_EXIT_STAGE_ENTRANCE;
        if (direction_changes(p, j)) {
            stage = CP_EXIT_STAGE_BRANCH_END;
            if (!index) {
                style = CP_EXIT_STYLE_BRANCH;
            }
        }
        if (a->first != b->first && a->last == b->last) {
            stage = CP_EXIT_STAGE_ENTRANCE_END;
        }
        if (b->kind != a->kind) {
            kind_events = (leg->header & CP_EXIT_HEADER_KIND_EVENTS) != 0;
            style = CP_EXIT_STYLE_KIND;
        }
        if ((a->first == b->first && a->last == b->last) || fork >= stage) {
            continue;
        }
        if (!kind_events) {
            add_event(p, -HALF, fork, stage, style, j);
            continue;
        }
        if (fork == CP_EXIT_STAGE_ENTRANCE) {
            add_event(p, -HALF, CP_EXIT_STAGE_ENTRANCE, CP_EXIT_STAGE_ENTRANCE_END,
                      CP_EXIT_STYLE_KIND, j);
        }
        if (stage > CP_EXIT_STAGE_ENTRANCE_END && fork <= CP_EXIT_STAGE_ENTRANCE_END) {
            add_event(p, -HALF, CP_EXIT_STAGE_ENTRANCE_END, CP_EXIT_STAGE_OUTGOING,
                      CP_EXIT_STYLE_BRANCH, j);
        }
        if (stage > CP_EXIT_STAGE_OUTGOING) {
            add_event(p, -HALF, CP_EXIT_STAGE_OUTGOING, stage, CP_EXIT_STYLE_KIND, j);
        }
    }
}
/* 1369F90: the outer forks at the first and last entrance lanes. */
static void edge_events(cp_exit_prepared_t *p) {
    unsigned n = p->row_count;
    for (unsigned k = 1; k < n; ++k) {
        if (p->rows[k].fork_last) {
            add_event(p, -HALF, CP_EXIT_STAGE_ENTRANCE_END, CP_EXIT_STAGE_OUTGOING,
                      direction_changes(p, k - 1) ? CP_EXIT_STYLE_EDGE_FORK_BRANCH
                                                  : CP_EXIT_STYLE_EDGE_FORK,
                      k - 1);
            break;
        }
    }
    for (unsigned j = n - 1; j-- > 0;) {
        if (p->rows[j].fork_first) {
            add_event(p, HALF, CP_EXIT_STAGE_ENTRANCE_END, CP_EXIT_STAGE_OUTGOING,
                      direction_changes(p, j) ? CP_EXIT_STYLE_EDGE_FORK_BRANCH
                                              : CP_EXIT_STYLE_EDGE_FORK,
                      j + 1);
            break;
        }
    }
}
/* 136A308: one boundary per direction change. */
static void branch_events(cp_exit_prepared_t *p) {
    for (unsigned i = 0; i < p->row_count; ++i) {
        if (direction_changes(p, i)) {
            add_event(p, -HALF, CP_EXIT_STAGE_BRANCH_END, CP_EXIT_STAGE_BRANCH_END,
                      CP_EXIT_STYLE_BRANCH_BOUNDARY, i);
        }
    }
}
/* 1369D9C (two-direction leg 0 only): a fork from an inner entrance lane is
 * drawn as a marking event instead of a taper; positions close the gap. */
static void inner_forks(cp_exit_prepared_t *p) {
    unsigned n = p->row_count, count = 0;
    int head = p->rows[0].first, tail = p->rows[n - 1].first;
    for (unsigned i = 0; i < n; ++i) {
        cp_exit_row_t *row = &p->rows[i];
        row->entrance = row->entrance - (float)(int)count;
        if (row->entrance_width == CP_EXIT_WIDTH_FIXED ||
            row->outgoing_width != CP_EXIT_WIDTH_FIXED) {
            continue;
        }
        if (head != tail && (row->first == head || row->first == tail)) {
            continue;
        }
        float position = -HALF;
        if (row->entrance_width == CP_EXIT_WIDTH_TOWARD_LAST) {
            row->entrance = row->entrance - LANE;
            position = HALF;
        }
        add_event(p, position, CP_EXIT_STAGE_ENTRANCE, CP_EXIT_STAGE_OUTGOING,
                  CP_EXIT_STYLE_INNER_FORK, i);
        row->entrance_width = CP_EXIT_WIDTH_FIXED;
        ++count;
    }
    if (count) {
        float shift = (float)(int)count * HALF;
        for (unsigned i = 0; i < n; ++i) {
            p->rows[i].entrance = p->rows[i].entrance + shift;
        }
    }
}
int cp_exit_model_finish(cp_exit_model_t *m) {
    unsigned legs = m->leg_count;
    int result = classify(&m->legs[0]);
    if (result != CP_EXIT_MODEL_OK) {
        return fail(m, result);
    }
    if (legs > 1) {
        m->legs[1].header = (uint8_t)((m->legs[1].header & ~CP_EXIT_HEADER_KIND_EVENTS) |
                                      (m->legs[0].header & CP_EXIT_HEADER_KIND_EVENTS));
        result = classify(&m->legs[1]);
        if (result != CP_EXIT_MODEL_OK) {
            return fail(m, result);
        }
    }
    for (unsigned k = 0; k < legs; ++k) {
        sort_unique(&m->legs[k]);
    }
    for (unsigned k = 0; k < legs; ++k) {
        result = validate(&m->legs[k]);
        if (result != CP_EXIT_MODEL_OK) {
            return fail(m, result);
        }
    }
    memset(m->prepared, 0, sizeof(m->prepared));
    if (prepare(&m->legs[0], &m->prepared[0], ORIGIN, 0) != CP_EXIT_MODEL_OK ||
        (legs > 1 &&
         prepare(&m->legs[1], &m->prepared[1], linked_start(m), 1) != CP_EXIT_MODEL_OK)) {
        return fail(m, CP_EXIT_MODEL_UNSUPPORTED);
    }
    for (unsigned k = 0; k < legs; ++k) {
        boundary_events(&m->legs[k], k, &m->prepared[k]);
        edge_events(&m->prepared[k]);
        branch_events(&m->prepared[k]);
    }
    if (m->legs[0].direction_count == CP_EXIT_MODEL_DIRECTION_CAPACITY) {
        inner_forks(&m->prepared[0]);
    }
    m->result = CP_EXIT_MODEL_OK;
    return CP_EXIT_MODEL_OK;
}

/* Identifier decoding (A27BF0). One hex digit per field. */
static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}
/* A2437C/A244F4 */
static int parse_record(const char *s, size_t n, cp_exit_record_t *r, uint8_t *direction,
                        uint8_t *to) {
    int v[CP_EXIT_ID_LINKED_CHARS];
    if (n != CP_EXIT_ID_RECORD_CHARS && n != CP_EXIT_ID_LINKED_CHARS) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        if ((v[i] = hex_digit(s[i])) < 0) {
            return 0;
        }
    }
    unsigned flags = (unsigned)v[3];
    r->from = (uint8_t)v[0];
    r->direction = (uint8_t)v[1];
    r->to = (uint8_t)v[2];
    r->forced = (flags & CP_EXIT_ID_FLAG_FORCED) != 0;
    r->recommended = r->forced || (flags & CP_EXIT_ID_FLAG_RECOMMENDED);
    r->kind = flags & CP_EXIT_ID_FLAG_KIND ? CP_EXIT_KIND_FLAGGED : CP_EXIT_KIND_ORDINARY;
    if (n == CP_EXIT_ID_LINKED_CHARS) {
        *direction = (uint8_t)v[4];
        *to = (uint8_t)v[5];
    }
    return 1;
}
/* SDString hex parse as the native call uses it: nonempty hex digits. */
static int parse_hex(const char *s, size_t n, unsigned *value) {
    unsigned v = 0;
    if (!n) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        int d = hex_digit(s[i]);
        if (d < 0) {
            return 0;
        }
        v = v * CP_EXIT_ID_RADIX + (unsigned)d;
    }
    *value = v;
    return 1;
}
static size_t span_until(const char *s, const char *end, char separator) {
    const char *p = s;
    while (p < end && *p != separator) {
        ++p;
    }
    return (size_t)(p - s);
}
int cp_exit_model_parse(cp_exit_model_t *m, const char *identifier) {
    cp_exit_model_init(m);
    if (!identifier || !*identifier) {
        return fail(m, CP_EXIT_MODEL_BAD_TOKEN);
    }
    const char *end = identifier + strlen(identifier);
    size_t main_n = span_until(identifier, end, CP_EXIT_ID_SECTION_SEPARATOR);
    const char *main_end = identifier + main_n;
    size_t n = span_until(identifier, main_end, CP_EXIT_ID_TOKEN_SEPARATOR);
    unsigned header;
    if (identifier + n == main_end) {
        return fail(m, CP_EXIT_MODEL_EMPTY);
    }
    if (!parse_hex(identifier, n, &header)) {
        return fail(m, CP_EXIT_MODEL_BAD_TOKEN);
    }
    m->legs[0].header = (uint8_t)(header & CP_EXIT_HEADER_BYTE_MASK);
    for (const char *s = identifier + n + 1;; s += n + 1) {
        cp_exit_record_t r;
        uint8_t direction = 0, to = 0;
        int result;
        n = span_until(s, main_end, CP_EXIT_ID_TOKEN_SEPARATOR);
        if (!parse_record(s, n, &r, &direction, &to)) {
            return fail(m, CP_EXIT_MODEL_BAD_TOKEN);
        }
        result = n == CP_EXIT_ID_RECORD_CHARS ? cp_exit_model_add(m, &r)
                                              : cp_exit_model_add_linked(m, &r, direction, to);
        if (result != CP_EXIT_MODEL_OK) {
            return fail(m, result);
        }
        if (s + n == main_end) {
            break;
        }
    }
    /* Additional sections: malformed ones are skipped, as natively. */
    for (const char *s = main_end; s < end;) {
        ++s;
        n = span_until(s, end, CP_EXIT_ID_SECTION_SEPARATOR);
        cp_exit_record_t r;
        uint8_t direction = 0, to = 0;
        if (parse_record(s, n, &r, &direction, &to)) {
            int result = n == CP_EXIT_ID_RECORD_CHARS
                             ? cp_exit_model_add_extra(m, &r)
                             : cp_exit_model_add_extra_linked(m, &r, direction, to);
            if (result != CP_EXIT_MODEL_OK) {
                return fail(m, result);
            }
        }
        s += n;
    }
    return cp_exit_model_finish(m);
}

/* Identifier encoding (A258D0). */
typedef struct {
    char *out;
    size_t size, length;
    int overflow;
} id_text_t;
static void id_append(id_text_t *t, const char *s) {
    size_t n = strlen(s);
    if (t->overflow || t->length + n >= t->size) {
        t->overflow = 1;
        return;
    }
    memcpy(t->out + t->length, s, n + 1);
    t->length += n;
}
static void id_field(id_text_t *t, const char *format, unsigned value) {
    char field[16];
    snprintf(field, sizeof(field), format, value);
    id_append(t, field);
}
/* A246A8 / A245F0 flags. A linked record keeps a flag only when both its
 * parts have it. */
static unsigned id_flags(const cp_exit_record_t *r, const cp_exit_record_t *next) {
    unsigned flags = next ? CP_EXIT_ID_FLAG_LINK : 0;
    if (r->recommended && (!next || next->recommended)) {
        flags |= CP_EXIT_ID_FLAG_RECOMMENDED;
    }
    if (r->forced && (!next || next->forced)) {
        flags |= CP_EXIT_ID_FLAG_FORCED;
    }
    if (r->kind == CP_EXIT_KIND_FLAGGED && (!next || next->kind == CP_EXIT_KIND_FLAGGED)) {
        flags |= CP_EXIT_ID_FLAG_KIND;
    }
    return flags;
}
static void id_record(id_text_t *t, const cp_exit_record_t *r, const cp_exit_record_t *next) {
    id_field(t, CP_EXIT_ID_FIELD_FORMAT, r->from);
    id_field(t, CP_EXIT_ID_FIELD_FORMAT, r->direction);
    id_field(t, CP_EXIT_ID_FIELD_FORMAT, r->to);
    id_field(t, CP_EXIT_ID_FIELD_FORMAT, id_flags(r, next));
    if (next) {
        id_field(t, CP_EXIT_ID_FIELD_FORMAT, next->direction);
        id_field(t, CP_EXIT_ID_FIELD_FORMAT, next->to);
    }
}
int cp_exit_model_identifier(const cp_exit_model_t *m, char *out, size_t size) {
    static const char token[] = {CP_EXIT_ID_TOKEN_SEPARATOR, 0};
    static const char section[] = {CP_EXIT_ID_SECTION_SEPARATOR, 0};
    id_text_t t = {out, size, 0, 0};
    if (!out || !size) {
        return -1;
    }
    out[0] = 0;
    if (m->result != CP_EXIT_MODEL_OK) {
        return 0;
    }
    const cp_exit_leg_t *leg = &m->legs[0];
    const cp_exit_leg_t *next = m->leg_count > 1 ? &m->legs[1] : NULL;
    id_field(&t, CP_EXIT_ID_HEADER_FORMAT, leg->header);
    id_append(&t, token);
    for (unsigned i = 0; i < leg->record_count; ++i) {
        const cp_exit_record_t *r = &leg->records[i];
        if (!next || r->direction != leg->recommended) {
            id_record(&t, r, NULL);
        } else {
            int written = 0;
            for (unsigned j = 0; j < next->record_count; ++j) {
                if (next->records[j].from == r->to) {
                    if (written) {
                        id_append(&t, token);
                    }
                    id_record(&t, r, &next->records[j]);
                    written = 1;
                }
            }
        }
        if (i + 1 < leg->record_count) {
            id_append(&t, token);
        }
    }
    for (unsigned i = 0; i < leg->extra_count; ++i) {
        id_append(&t, section);
        id_record(&t, &leg->extras[i], NULL);
    }
    if (t.overflow) {
        out[0] = 0;
        return -1;
    }
    return (int)t.length;
}
