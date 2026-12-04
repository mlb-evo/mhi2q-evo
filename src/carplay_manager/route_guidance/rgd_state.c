#include "rgd_state.h"
#include "../../common/async_log.h"
#include "../../common/iap2/iap2_messages.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Java CarplayBus text grammar: optional "@object" line, then "key:type:value"
 * lines. Java ignores the type character; it is kept for diagnostics. */
#define RGD_TEXT_OBJECT "@routeguidance\n"
#define RGD_TEXT_NUMBER 'n'
#define RGD_TEXT_STRING 's'
#define RGD_KEY_BYTES 64u
#define RGD_LIST_TEXT_BYTES 128u
#define RGD_LANE_DESC_TEXT_BYTES 600u
#define RGD_LANE_ANGLE_TEXT_BYTES 1200u
/* Java receives slot versions in 1..65535; zero means "never assigned". */
#define RGD_VERSION_MODULUS 65535u
#define RGD_REJECTION_LOG_LIMIT 8u

struct text {
    char *p;
    size_t cap, n;
    int overflow;
};

static void put(struct text *t, const char *s, size_t n) {
    if (t->overflow || n > t->cap - t->n) {
        t->overflow = 1;
        return;
    }
    memcpy(t->p + t->n, s, n);
    t->n += n;
}

static void key_begin(struct text *t, const char *key, char type) {
    const char separator[] = {':', type, ':'};
    put(t, key, strlen(key));
    put(t, separator, sizeof(separator));
}

static void kv_int(struct text *t, const char *key, long long value) {
    char number[32];
    int n = snprintf(number, sizeof(number), "%lld", value);
    key_begin(t, key, RGD_TEXT_NUMBER);
    put(t, number, n > 0 ? (size_t)n : 0);
    put(t, "\n", 1);
}

static void kv_uint(struct text *t, const char *key, unsigned long long value) {
    char number[32];
    int n = snprintf(number, sizeof(number), "%llu", value);
    key_begin(t, key, RGD_TEXT_NUMBER);
    put(t, number, n > 0 ? (size_t)n : 0);
    put(t, "\n", 1);
}

/* Controls would split the line-based frame; they become spaces. */
static void kv_str(struct text *t, const char *key, const char *value) {
    key_begin(t, key, RGD_TEXT_STRING);
    for (; *value; ++value) {
        char c = (unsigned char)*value < 0x20 ? ' ' : *value;
        put(t, &c, 1);
    }
    put(t, "\n", 1);
}

/* Maneuver keys are "m<slot>_", lane-event keys "lg<slot>_". */
static const char *slot_key(char *out, char prefix, unsigned slot, const char *field) {
    snprintf(out, RGD_KEY_BYTES, "%s%u_%s", prefix == 'm' ? "m" : "lg", slot, field);
    return out;
}

/* Comma/pipe-joined lists. Truncation is bounded by the buffer. */
static void append(char *out, size_t cap, size_t *at, const char *format, long long value,
                   int first, const char *separator) {
    if (*at >= cap) {
        return;
    }
    int n = snprintf(out + *at, cap - *at, "%s", first ? "" : separator);
    if (n > 0) {
        *at += (size_t)n < cap - *at ? (size_t)n : cap - *at - 1;
    }
    n = snprintf(out + *at, cap - *at, format, value);
    if (n > 0) {
        *at += (size_t)n < cap - *at ? (size_t)n : cap - *at - 1;
    }
}

static void text_begin(struct rgd_state *s, struct text *t) {
    t->p = s->text;
    t->cap = sizeof(s->text);
    t->n = 0;
    t->overflow = 0;
    put(t, RGD_TEXT_OBJECT, sizeof(RGD_TEXT_OBJECT) - 1);
}

static void text_publish(struct rgd_state *s, struct text *t) {
    if (t->overflow) {
        if (++s->text_overflows <= RGD_REJECTION_LOG_LIMIT) {
            cp_log_printf("route_guidance stage=text_overflow capacity=%u count=%u\n",
                          (unsigned)t->cap, s->text_overflows);
        }
        return;
    }
    ++s->published;
    if (s->publish) {
        s->publish(s->context, t->p, t->n);
    }
}

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void maneuver_map_reset(struct rgd_state *s) {
    /* Java may never see a debounced route_state=0; a monotonic generation
     * distinguishes reused slot versions. */
    s->distance_observed_ms = 0;
    uint64_t generation = monotonic_ms();
    s->route_generation = generation > s->route_generation ? generation : s->route_generation + 1;
    s->current_list_present = 0;
    s->current_list_count = 0;
    s->seq_counter = s->version_counter = s->lane_born_counter = 0;
    for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
        s->slot_index[i] = s->lane_slot_index[i] = RGD_SLOT_EMPTY;
        s->slot_seq[i] = s->slot_version[i] = s->lane_slot_born[i] = 0;
        s->slot_cache[i].present = 0;
        s->lane_cache[i].present = 0;
    }
}

static void zero_cancel(struct rgd_state *s, const char *why) {
    if (!s->zero_started_ms) {
        return;
    }
    cp_log_printf("route_guidance stage=reset_cancelled by=%s state=%u reroute=%d\n", why,
                  s->last_route_state, s->zero_from_reroute);
    s->zero_started_ms = s->zero_deadline_ms = 0;
    s->zero_from_reroute = 0;
}

static int update_has_active_evidence(const struct rgd_update *u) {
    return ((u->present & RGD_UPD_ROUTE_STATE) && u->route_state > 0) ||
           ((u->present & RGD_UPD_MANEUVER_COUNT) && u->maneuver_count > 0) ||
           ((u->present & RGD_UPD_MANEUVER_LIST) && u->maneuver_list_count > 0) ||
           ((u->present & RGD_UPD_DIST_TO_MANEUVER) && u->dist_to_maneuver > 0) ||
           ((u->present & RGD_UPD_DISTANCE_REMAINING) && u->distance_remaining > 0) ||
           ((u->present & RGD_UPD_DESTINATION) && u->destination[0]) ||
           ((u->present & RGD_UPD_CURRENT_ROAD) && u->current_road[0]);
}

/* Fields Java consumes; LaneGuidanceTotal is decoded but not published. */
static const uint32_t RGD_UPD_WRITE_MASK =
    RGD_UPD_COMPONENT_IDS | RGD_UPD_ROUTE_STATE | RGD_UPD_MANEUVER_STATE | RGD_UPD_CURRENT_ROAD |
    RGD_UPD_DESTINATION | RGD_UPD_ETA | RGD_UPD_TIME_REMAINING | RGD_UPD_DISTANCE_REMAINING |
    RGD_UPD_DISTANCE_STRING | RGD_UPD_DISTANCE_UNITS | RGD_UPD_DIST_TO_MANEUVER |
    RGD_UPD_DIST_TO_MANEUVER_STR | RGD_UPD_DIST_TO_MANEUVER_UNITS | RGD_UPD_MANEUVER_COUNT |
    RGD_UPD_MANEUVER_LIST | RGD_UPD_SHOWN_IN_APP | RGD_UPD_LANE_INDEX | RGD_UPD_LANE_SHOWING |
    RGD_UPD_SOURCE_NAME | RGD_UPD_SOURCE_SUPPORTS_RG;

static void update_cache_merge(struct rgd_state *s, const struct rgd_update *u) {
    struct rgd_update *c = &s->update_cache;
    /* Distance-to-maneuver belongs to the current list head. Invalidate it
     * when the head changes so a fresh distance in this same update wins. */
    if ((u->present & RGD_UPD_MANEUVER_LIST) && (c->present & RGD_UPD_MANEUVER_LIST) &&
        c->maneuver_list_count &&
        (!u->maneuver_list_count || u->maneuver_list[0] != c->maneuver_list[0])) {
        c->present &= ~(uint32_t)(RGD_UPD_DIST_TO_MANEUVER | RGD_UPD_DIST_TO_MANEUVER_STR |
                                  RGD_UPD_DIST_TO_MANEUVER_UNITS);
        c->dist_to_maneuver = 0;
        c->dist_to_maneuver_string[0] = 0;
        c->dist_to_maneuver_units = 0;
    }
#define MERGE(bit, field)                                                                          \
    if (u->present & (bit))                                                                        \
    memcpy(&c->field, &u->field, sizeof(c->field))
    MERGE(RGD_UPD_COMPONENT_IDS, component_ids);
    MERGE(RGD_UPD_COMPONENT_IDS, component_count);
    MERGE(RGD_UPD_ROUTE_STATE, route_state);
    MERGE(RGD_UPD_MANEUVER_STATE, maneuver_state);
    MERGE(RGD_UPD_CURRENT_ROAD, current_road);
    MERGE(RGD_UPD_DESTINATION, destination);
    MERGE(RGD_UPD_ETA, eta);
    MERGE(RGD_UPD_TIME_REMAINING, time_remaining);
    MERGE(RGD_UPD_DISTANCE_REMAINING, distance_remaining);
    MERGE(RGD_UPD_DISTANCE_STRING, distance_string);
    MERGE(RGD_UPD_DISTANCE_UNITS, distance_units);
    MERGE(RGD_UPD_DIST_TO_MANEUVER, dist_to_maneuver);
    MERGE(RGD_UPD_DIST_TO_MANEUVER_STR, dist_to_maneuver_string);
    MERGE(RGD_UPD_DIST_TO_MANEUVER_UNITS, dist_to_maneuver_units);
    MERGE(RGD_UPD_MANEUVER_COUNT, maneuver_count);
    MERGE(RGD_UPD_MANEUVER_LIST, maneuver_list);
    MERGE(RGD_UPD_MANEUVER_LIST, maneuver_list_count);
    MERGE(RGD_UPD_SHOWN_IN_APP, shown_in_app);
    MERGE(RGD_UPD_LANE_INDEX, lane_index);
    MERGE(RGD_UPD_LANE_SHOWING, lane_showing);
    MERGE(RGD_UPD_SOURCE_NAME, source_name);
    MERGE(RGD_UPD_SOURCE_SUPPORTS_RG, source_supports_rg);
#undef MERGE
    c->present |= u->present & RGD_UPD_WRITE_MASK;
}

static int min_current_index(const struct rgd_state *s) {
    if (!s->current_list_count) {
        return -1;
    }
    unsigned min = s->current_list[0];
    for (unsigned i = 1; i < s->current_list_count; ++i) {
        if (s->current_list[i] < min) {
            min = s->current_list[i];
        }
    }
    return (int)min;
}

/* MHI3 isRouteGuidanceManeuverIndexGreater, relaxed: an empty current list
 * accepts (a transient reset clears it before the new route's 0x5202 arrive,
 * and iOS never resends an index it already sent). */
static int can_process_maneuver(const struct rgd_state *s, unsigned index) {
    if (!s->have_update) {
        return 0;
    }
    if (!s->current_list_present || !s->current_list_count ||
        s->last_route_state == IAP2_RGD_ROUTE_REROUTING) {
        return 1;
    }
    return (int)index >= min_current_index(s);
}

static int is_active_index(const struct rgd_state *s, unsigned index) {
    if (!s->current_list_present) {
        return 0;
    }
    for (unsigned i = 0; i < s->current_list_count; ++i) {
        if (s->current_list[i] == index) {
            return 1;
        }
    }
    return 0;
}

static int find_slot(const struct rgd_state *s, unsigned index) {
    for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
        if (s->slot_index[i] == index) {
            return (int)i;
        }
    }
    return -1;
}

/* Existing slot (LRU touch) or a new one; never evicts an active-list slot
 * unless every slot is active. */
static int slot_for_index(struct rgd_state *s, unsigned index) {
    int slot = find_slot(s, index);
    if (slot >= 0) {
        s->slot_seq[slot] = ++s->seq_counter;
        return slot;
    }
    slot = find_slot(s, RGD_SLOT_EMPTY);
    if (slot < 0) {
        uint32_t best = UINT32_MAX;
        for (int pass = 0; pass < 2 && slot < 0; ++pass) {
            for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
                if ((!pass && is_active_index(s, s->slot_index[i])) || s->slot_seq[i] >= best) {
                    continue;
                }
                best = s->slot_seq[i];
                slot = (int)i;
            }
        }
        memset(&s->slot_cache[slot], 0, sizeof(s->slot_cache[slot]));
    }
    s->slot_index[slot] = (uint16_t)index;
    s->slot_seq[slot] = ++s->seq_counter;
    s->slot_version[slot] = ++s->version_counter;
    return slot;
}

/* Lane events are keyed by their own index. iOS sends a window of upcoming
 * events (only ones missing from its sent-cache) before the 0x5201 that makes
 * one current; a full cache drops the oldest-born event except the active
 * one. Lookups never reorder anything. */
static int lane_slot_for_index(struct rgd_state *s, unsigned index) {
    int victim = -1;
    int have_active = (s->update_cache.present & RGD_UPD_LANE_INDEX) != 0;
    for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
        if (s->lane_slot_index[i] == index) {
            return (int)i;
        }
    }
    for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
        unsigned current = s->lane_slot_index[i];
        if (current == RGD_SLOT_EMPTY) {
            victim = (int)i;
            break;
        }
        if (have_active && current == s->update_cache.lane_index) {
            continue;
        }
        if (victim < 0 || s->lane_slot_born[i] < s->lane_slot_born[victim]) {
            victim = (int)i;
        }
    }
    if (victim < 0) {
        victim = 0;
    }
    s->lane_slot_index[victim] = (uint16_t)index;
    s->lane_slot_born[victim] = ++s->lane_born_counter;
    memset(&s->lane_cache[victim], 0, sizeof(s->lane_cache[victim]));
    return victim;
}

/* On a 0x5201 that carries the current lane index: events below it are
 * never needed again (iOS re-sends anything it does not hold). */
static void drop_passed_lane_events(struct rgd_state *s, unsigned active) {
    for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
        if (s->lane_slot_index[i] == RGD_SLOT_EMPTY || s->lane_slot_index[i] >= active) {
            continue;
        }
        s->lane_slot_index[i] = RGD_SLOT_EMPTY;
        s->lane_slot_born[i] = 0;
        s->lane_cache[i].present = 0;
    }
}

static int lane_slot_has_data(const struct rgd_state *s, unsigned slot) {
    const unsigned both = RGD_LANE_GUIDANCE_INDEX | RGD_LANE_INFORMATIONS;
    return (s->lane_cache[slot].present & both) == both;
}

static void write_lane_vectors(struct text *t, unsigned slot, const struct rgd_lane *lanes,
                               unsigned count) {
    char key[RGD_KEY_BYTES], positions[RGD_LIST_TEXT_BYTES] = "",
                             directions[RGD_LIST_TEXT_BYTES] = "", status[RGD_LIST_TEXT_BYTES] = "",
                             descriptions[RGD_LANE_DESC_TEXT_BYTES] = "",
                             angles[RGD_LANE_ANGLE_TEXT_BYTES] = "";
    size_t p = 0, d = 0, st = 0, ds = 0, a = 0;
    for (unsigned j = 0; j < count && j < RGD_MAX_LANES; ++j) {
        append(positions, sizeof(positions), &p, "%lld", lanes[j].position, !j, ",");
        append(directions, sizeof(directions), &d, "%lld", lanes[j].direction, !j, ",");
        append(status, sizeof(status), &st, "%lld", lanes[j].status, !j, ",");
        if (j && ds < sizeof(descriptions) - 1) {
            descriptions[ds++] = '|';
        }
        int n = snprintf(descriptions + ds, sizeof(descriptions) - ds, "%s", lanes[j].description);
        if (n > 0) {
            ds += (size_t)n < sizeof(descriptions) - ds ? (size_t)n : sizeof(descriptions) - ds - 1;
        }
        if (j && a < sizeof(angles) - 1) {
            angles[a++] = '|';
        }
        angles[a] = 0;
        for (unsigned k = 0; k < lanes[j].angle_count && k < RGD_MAX_LANE_ANGLES; ++k) {
            append(angles, sizeof(angles), &a, "%lld", lanes[j].angles[k], !k, ",");
        }
    }
    kv_str(t, slot_key(key, 'l', slot, "lane_positions"), positions);
    kv_str(t, slot_key(key, 'l', slot, "lane_directions"), directions);
    kv_str(t, slot_key(key, 'l', slot, "lane_status"), status);
    kv_str(t, slot_key(key, 'l', slot, "lane_desc"), descriptions);
    kv_str(t, slot_key(key, 'l', slot, "lane_angles"), angles);
}

/* The complete cached record, including an empty reserved slot: omitted
 * fields are absent, not deltas retaining an earlier payload. */
static void write_slot(struct rgd_state *s, struct text *t, unsigned slot) {
    const struct rgd_maneuver *m = &s->slot_cache[slot];
    char key[RGD_KEY_BYTES];
    kv_int(t, slot_key(key, 'm', slot, "full"), 1);
    if (m->present & RGD_MAN_TYPE) {
        kv_int(t, slot_key(key, 'm', slot, "type"), m->type);
    }
    if (m->present & RGD_MAN_EXIT_ANGLE) {
        kv_int(t, slot_key(key, 'm', slot, "turn_angle"), m->exit_angle);
        kv_int(t, slot_key(key, 'm', slot, "exit_angle"), m->exit_angle);
    }
    if (m->present & RGD_MAN_JUNCTION_TYPE) {
        kv_int(t, slot_key(key, 'm', slot, "junction_type"), m->junction_type);
    }
    if (m->present & RGD_MAN_DRIVING_SIDE) {
        kv_int(t, slot_key(key, 'm', slot, "driving_side"), m->driving_side);
    }
    if (m->present & RGD_MAN_DISTANCE_BETWEEN) {
        kv_uint(t, slot_key(key, 'm', slot, "distance"), m->distance_between);
    }
    if (m->present & RGD_MAN_DISTANCE_STRING) {
        kv_str(t, slot_key(key, 'm', slot, "distance_str"), m->distance_string);
    }
    if (m->present & RGD_MAN_DISTANCE_UNITS) {
        kv_int(t, slot_key(key, 'm', slot, "distance_units"), m->distance_units);
    }
    if (m->present & RGD_MAN_DESCRIPTION) {
        kv_str(t, slot_key(key, 'm', slot, "name"), m->description);
    }
    if (m->present & RGD_MAN_AFTER_ROAD) {
        kv_str(t, slot_key(key, 'm', slot, "after_road"), m->after_road);
    }
    if (m->present & RGD_MAN_JUNCTION_ANGLES) {
        char list[RGD_LIST_TEXT_BYTES] = "";
        size_t at = 0;
        for (unsigned j = 0; j < m->junction_angle_count; ++j) {
            append(list, sizeof(list), &at, "%lld", m->junction_angles[j], !j, ",");
        }
        kv_str(t, slot_key(key, 'm', slot, "junction_angles"), list);
    }
    /* Bumps only when a different iOS maneuver takes the slot, so Java sees
     * transitions even when type/angles repeat. */
    kv_uint(t, slot_key(key, 'm', slot, "ver"), s->slot_version[slot] % RGD_VERSION_MODULUS + 1u);
    if (m->present & RGD_MAN_EXIT_INFO) {
        kv_int(t, slot_key(key, 'm', slot, "exit_info_len"), m->exit_info_bytes);
        kv_str(t, slot_key(key, 'm', slot, "exit_info"), m->exit_info);
    }
}

static void write_lane_slot(const struct rgd_state *s, struct text *t, unsigned slot) {
    char key[RGD_KEY_BYTES];
    if (lane_slot_has_data(s, slot)) {
        const struct rgd_lane_guidance *l = &s->lane_cache[slot];
        kv_int(t, slot_key(key, 'l', slot, "index"), l->index);
        kv_int(t, slot_key(key, 'l', slot, "lane_count"), l->lane_count);
        kv_int(t, slot_key(key, 'l', slot, "lane_complete"), l->complete);
        write_lane_vectors(t, slot, l->lanes, l->lane_count);
    } else {
        kv_int(t, slot_key(key, 'l', slot, "index"), -1);
        kv_int(t, slot_key(key, 'l', slot, "lane_count"), -1);
        kv_int(t, slot_key(key, 'l', slot, "lane_complete"), 0);
        write_lane_vectors(t, slot, NULL, 0);
    }
}

/* One complete EVT_RGD_UPDATE: route generation, cached update fields, the
 * active maneuver list as slot numbers with those slots' complete records,
 * and every lane slot (set or clear). A new ManeuverList is adopted only from
 * an update that carried one; its entries reserve slots immediately so a
 * prefetched turn can never be promoted to the current maneuver. */
static void write_position(struct rgd_state *s, struct text *t) {
    kv_uint(t, CP_NAV_KEY_DISTANCE_AT, s->distance_observed_ms);
    kv_uint(t, CP_NAV_KEY_FIX_VALID, s->fix.valid);
    kv_uint(t, CP_NAV_KEY_FIX_EPOCH, s->fix.source_epoch);
    kv_uint(t, CP_NAV_KEY_FIX_AT, s->fix.observed_ms);
    kv_int(t, CP_NAV_KEY_LAT_E7, s->fix.latitude_e7);
    kv_int(t, CP_NAV_KEY_LON_E7, s->fix.longitude_e7);
    kv_uint(t, CP_NAV_KEY_COURSE_MDEG, s->fix.course_mdeg);
    kv_uint(t, CP_NAV_KEY_SPEED_MM_S, s->fix.speed_mm_s);
}

static void write_snapshot(struct rgd_state *s, const struct rgd_update *current, int have_extra) {
    const struct rgd_update *u = &s->update_cache;
    uint32_t present = u->present & RGD_UPD_WRITE_MASK;
    int listed[RGD_MAX_MANEUVER_LIST], listed_count = 0, have_lanes = 0;
    struct text t;
    for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
        have_lanes |= lane_slot_has_data(s, i);
    }
    if (!present && !have_extra && !have_lanes) {
        return;
    }
    if (current && (current->present & RGD_UPD_MANEUVER_LIST)) {
        s->current_list_present = 1;
        s->current_list_count = current->maneuver_list_count;
        memcpy(s->current_list, current->maneuver_list, sizeof(s->current_list));
        for (unsigned i = 0; i < s->current_list_count; ++i) {
            (void)slot_for_index(s, s->current_list[i]);
        }
    }
    text_begin(s, &t);
    kv_uint(&t, "route_generation", s->route_generation);
    write_position(s, &t);
    if (present & RGD_UPD_ROUTE_STATE) {
        kv_int(&t, "route_state", u->route_state);
    }
    if (present & RGD_UPD_MANEUVER_STATE) {
        kv_int(&t, "maneuver_state", u->maneuver_state);
    }
    if (present & RGD_UPD_DISTANCE_REMAINING) {
        kv_uint(&t, "dist_dest_m", u->distance_remaining);
    }
    if (present & RGD_UPD_DIST_TO_MANEUVER) {
        kv_uint(&t, "dist_maneuver_m", u->dist_to_maneuver);
    } else if (present & RGD_UPD_MANEUVER_LIST) {
        /* Explicit unknown: omission would retain Java's previous distance. */
        kv_int(&t, "dist_maneuver_m", -1);
    }
    if (present & RGD_UPD_ETA) {
        kv_uint(&t, "eta_seconds", u->eta);
    }
    if (present & RGD_UPD_TIME_REMAINING) {
        kv_uint(&t, "time_remaining_seconds", u->time_remaining);
    }
    if (present & RGD_UPD_CURRENT_ROAD) {
        kv_str(&t, "current_road", u->current_road);
    }
    if (present & RGD_UPD_DESTINATION) {
        kv_str(&t, "destination", u->destination);
    }
    if (present & RGD_UPD_DISTANCE_UNITS) {
        kv_int(&t, "dist_dest_units", u->distance_units);
    }
    if (present & RGD_UPD_DIST_TO_MANEUVER_UNITS) {
        kv_int(&t, "dist_maneuver_units", u->dist_to_maneuver_units);
    }
    if (present & RGD_UPD_DISTANCE_STRING) {
        kv_str(&t, "dist_dest_str", u->distance_string);
    }
    if (present & RGD_UPD_DIST_TO_MANEUVER_STR) {
        kv_str(&t, "dist_maneuver_str", u->dist_to_maneuver_string);
    }
    if (present & RGD_UPD_LANE_INDEX) {
        kv_int(&t, "lane_guidance_index", u->lane_index);
    }
    if (present & RGD_UPD_LANE_SHOWING) {
        kv_int(&t, "lane_guidance_showing", u->lane_showing);
    }
    if (present & RGD_UPD_SOURCE_NAME) {
        kv_str(&t, "source_name", u->source_name);
    }
    if (present & RGD_UPD_SOURCE_SUPPORTS_RG) {
        kv_int(&t, "source_supports_rg", u->source_supports_rg);
    }
    if (present & RGD_UPD_SHOWN_IN_APP) {
        kv_int(&t, "visible_in_app", u->shown_in_app);
    }
    if (present & RGD_UPD_COMPONENT_IDS) {
        char list[RGD_LIST_TEXT_BYTES] = "";
        size_t at = 0;
        kv_int(&t, "component_count", u->component_count);
        for (unsigned i = 0; i < u->component_count; ++i) {
            append(list, sizeof(list), &at, "%lld", u->component_ids[i], !i, ",");
        }
        kv_str(&t, "component_ids", list);
    }
    if (present & RGD_UPD_MANEUVER_COUNT) {
        kv_int(&t, "maneuver_count", u->maneuver_count);
    }
    if (s->current_list_present) {
        /* Pure lookup: no LRU touch. Reserved empty slots keep their position
         * and publish their version so Java clears a previous occupant. */
        char list[RGD_LIST_TEXT_BYTES] = "";
        size_t at = 0;
        for (unsigned i = 0; i < s->current_list_count; ++i) {
            int slot = find_slot(s, s->current_list[i]);
            if (slot < 0) {
                continue;
            }
            append(list, sizeof(list), &at, "%lld", slot, !listed_count, ",");
            listed[listed_count++] = slot;
        }
        kv_str(&t, "maneuver_list", list);
    }
    for (int i = 0; i < listed_count; ++i) {
        write_slot(s, &t, (unsigned)listed[i]);
    }
    for (unsigned i = 0; i < RGD_SLOT_COUNT; ++i) {
        write_lane_slot(s, &t, i);
    }
    text_publish(s, &t);
}

static void receive_update(struct rgd_state *s, const struct rgd_update *u, uint64_t now) {
    int suppress = 0;
    int hard_clear = (u->present & RGD_UPD_SOURCE_SUPPORTS_RG) && !u->source_supports_rg;
    s->have_update = 1;
    if (u->present & RGD_UPD_ROUTE_STATE) {
        uint8_t previous = s->last_route_state;
        s->last_route_state = u->route_state;
        if (u->route_state != IAP2_RGD_ROUTE_NO_ROUTE) {
            zero_cancel(s, "route_state");
            s->emitted_route_state = u->route_state;
        } else if (hard_clear) {
            memset(&s->update_cache, 0, sizeof(s->update_cache));
            maneuver_map_reset(s);
            zero_cancel(s, "hard_clear");
            s->emitted_route_state = IAP2_RGD_ROUTE_NO_ROUTE;
        } else if (s->emitted_route_state != IAP2_RGD_ROUTE_NO_ROUTE) {
            /* Reset frame: hold it from Java until active evidence, hard
             * clear, disconnect or (non-reroute) silence. */
            int reroute = previous == IAP2_RGD_ROUTE_REROUTING ||
                          s->emitted_route_state == IAP2_RGD_ROUTE_REROUTING;
            memset(&s->update_cache, 0, sizeof(s->update_cache));
            if (previous != IAP2_RGD_ROUTE_NO_ROUTE) {
                maneuver_map_reset(s);
            }
            if (!s->zero_started_ms) {
                s->zero_started_ms = now ? now : 1;
                s->zero_from_reroute = reroute;
                s->zero_deadline_ms = reroute ? 0 : now + RGD_ROUTE_ZERO_GRACE_MS;
                cp_log_printf("route_guidance stage=reset_held previous=%u reroute=%d\n", previous,
                              reroute);
            }
            suppress = 1;
        }
    } else if (update_has_active_evidence(u)) {
        zero_cancel(s, "active_update");
    } else if (!hard_clear && s->zero_started_ms) {
        suppress = 1;
    }
    if (suppress || !(u->present & RGD_UPD_WRITE_MASK)) {
        return;
    }
    if ((u->present & RGD_UPD_MANEUVER_LIST) &&
        (!u->maneuver_list_count || !s->current_list_count ||
         u->maneuver_list[0] != s->current_list[0])) {
        s->distance_observed_ms = 0;
    }
    if (u->present & RGD_UPD_DIST_TO_MANEUVER) {
        s->distance_observed_ms = now;
    }
    update_cache_merge(s, u);
    if (u->present & RGD_UPD_LANE_INDEX) {
        drop_passed_lane_events(s, u->lane_index);
    }
    write_snapshot(s, u, 0);
}

/* One line per 0x5202: shows whether the phone sent the junction shape
 * (junctionType, junctionElementAngles, exit angle) behind the BAP side streets. */
static void log_maneuver(const struct rgd_maneuver *m, int accepted) {
    char angles[RGD_MAX_JUNCTION_ANGLES * 7 + 1];
    size_t at = 0;
    angles[0] = '\0';
    for (unsigned j = 0; j < m->junction_angle_count; ++j) {
        append(angles, sizeof(angles), &at, "%lld", m->junction_angles[j], !j, ",");
    }
    cp_log_printf("route_guidance stage=maneuver index=%u accepted=%d present=0x%04lx type=%u "
                  "junction_type=%u has_junction_type=%d exit_angle=%d has_exit_angle=%d "
                  "junction_angles=%u [%s] driving_side=%u\n",
                  m->present & RGD_MAN_INDEX ? (unsigned)m->index : 0u, accepted,
                  (unsigned long)m->present, m->present & RGD_MAN_TYPE ? (unsigned)m->type : 0u,
                  (unsigned)m->junction_type, !!(m->present & RGD_MAN_JUNCTION_TYPE),
                  (int)m->exit_angle, !!(m->present & RGD_MAN_EXIT_ANGLE),
                  (unsigned)m->junction_angle_count, angles, (unsigned)m->driving_side);
}

static void receive_maneuver(struct rgd_state *s, const struct rgd_maneuver *m) {
    const uint32_t content =
        RGD_MAN_TYPE | RGD_MAN_EXIT_ANGLE | RGD_MAN_JUNCTION_TYPE | RGD_MAN_DRIVING_SIDE |
        RGD_MAN_DISTANCE_BETWEEN | RGD_MAN_DISTANCE_STRING | RGD_MAN_DISTANCE_UNITS |
        RGD_MAN_DESCRIPTION | RGD_MAN_AFTER_ROAD | RGD_MAN_JUNCTION_ANGLES | RGD_MAN_EXIT_INFO;
    zero_cancel(s, "maneuver");
    int accepted =
        (m->present & RGD_MAN_INDEX) && (m->present & content) && can_process_maneuver(s, m->index);
    log_maneuver(m, accepted);
    if (!accepted) {
        return;
    }
    s->slot_cache[slot_for_index(s, m->index)] = *m;
    write_snapshot(s, NULL, 1);
}

/* 0x5204 only fills the cache; the active event comes from 0x5201 and Java
 * selects the lane slot whose lgN_index matches it. */
static void receive_lane_guidance(struct rgd_state *s, const struct rgd_lane_guidance *l) {
    zero_cancel(s, "lane");
    if (!(l->present & RGD_LANE_INFORMATIONS)) {
        return;
    }
    if (!(l->present & RGD_LANE_GUIDANCE_INDEX)) {
        cp_log_puts("route_guidance stage=lane_without_index action=dropped");
        return;
    }
    struct rgd_lane_guidance *dst = &s->lane_cache[lane_slot_for_index(s, l->index)];
    *dst = *l;
    if ((dst->present & RGD_LANE_GUIDANCE_DESC) && dst->description[0]) {
        for (unsigned i = 0; i < dst->lane_count && i < RGD_MAX_LANES; ++i) {
            if (!dst->lanes[i].description[0]) {
                snprintf(dst->lanes[i].description, sizeof(dst->lanes[i].description), "%s",
                         dst->description);
            }
        }
    }
    write_snapshot(s, NULL, 0);
}

void rgd_state_init(struct rgd_state *s, rgd_publish_fn publish, void *context) {
    memset(s, 0, offsetof(struct rgd_state, text));
    s->publish = publish;
    s->context = context;
    maneuver_map_reset(s);
}

void rgd_state_clear(struct rgd_state *s, const char *reason) {
    struct text t;
    memset(&s->fix, 0, sizeof(s->fix));
    s->have_update = 0;
    s->last_route_state = s->emitted_route_state = IAP2_RGD_ROUTE_NO_ROUTE;
    s->zero_started_ms = s->zero_deadline_ms = 0;
    s->zero_from_reroute = 0;
    maneuver_map_reset(s);
    memset(&s->update_cache, 0, sizeof(s->update_cache));
    text_begin(s, &t);
    kv_uint(&t, "route_generation", s->route_generation);
    write_position(s, &t);
    kv_int(&t, "route_state", IAP2_RGD_ROUTE_NO_ROUTE);
    kv_int(&t, "maneuver_count", 0);
    if (reason) {
        kv_str(&t, "disconnect_reason", reason);
    }
    text_publish(s, &t);
    cp_log_printf("route_guidance stage=cleared reason=%s\n", reason ? reason : "none");
}

int rgd_state_receive(struct rgd_state *s, unsigned id, const unsigned char *m, size_t n,
                      uint64_t now) {
    int unknown;
    if (id == IAP2_MSG_ROUTE_GUIDANCE_UPDATE) {
        struct rgd_update u;
        unknown = rgd_parse_update(m, n, &u);
        if (unknown >= 0) {
            receive_update(s, &u, now);
        }
    } else if (id == IAP2_MSG_ROUTE_GUIDANCE_MANEUVER_UPDATE) {
        struct rgd_maneuver man;
        unknown = rgd_parse_maneuver(m, n, &man);
        if (unknown >= 0) {
            receive_maneuver(s, &man);
        }
    } else if (id == IAP2_MSG_LANE_GUIDANCE_UPDATE) {
        struct rgd_lane_guidance lane;
        unknown = rgd_parse_lane_guidance(m, n, &lane);
        if (unknown >= 0) {
            receive_lane_guidance(s, &lane);
        }
    } else {
        return 0;
    }
    if (unknown < 0) {
        if (++s->rejected_messages <= RGD_REJECTION_LOG_LIMIT) {
            cp_log_printf("route_guidance stage=malformed id=0x%04x bytes=%lu count=%u\n", id,
                          (unsigned long)n, s->rejected_messages);
        }
    } else if (unknown) {
        s->unknown_tlvs += (unsigned)unknown;
        if (s->unknown_tlvs <= RGD_REJECTION_LOG_LIMIT) {
            cp_log_printf("route_guidance stage=unknown_tlv id=0x%04x count=%d total=%u\n", id,
                          unknown, s->unknown_tlvs);
        }
    }
    return 1;
}

void rgd_state_tick(struct rgd_state *s, uint64_t now) {
    struct text t;
    if (!s->zero_started_ms || s->emitted_route_state == IAP2_RGD_ROUTE_NO_ROUTE ||
        s->zero_from_reroute || !s->zero_deadline_ms || now < s->zero_deadline_ms) {
        return;
    }
    cp_log_printf("route_guidance stage=reset_released elapsed_ms=%llu\n",
                  (unsigned long long)(now - s->zero_started_ms));
    s->emitted_route_state = IAP2_RGD_ROUTE_NO_ROUTE;
    s->zero_started_ms = s->zero_deadline_ms = 0;
    text_begin(s, &t);
    kv_int(&t, "route_state", IAP2_RGD_ROUTE_NO_ROUTE);
    kv_int(&t, "maneuver_count", 0);
    text_publish(s, &t);
}

void rgd_state_position(struct rgd_state *s, const struct cp_nav_fix *fix, uint64_t now) {
    enum cp_nav_fix_diagnostic input = cp_nav_fix_diagnose(fix, now);
    unsigned publish_active =
        s->have_update && s->emitted_route_state == IAP2_RGD_ROUTE_SET && !s->zero_started_ms;
    /* This describes the input and the existing publication gate, even when
     * identical evidence does not require another sticky snapshot. */
    unsigned diagnostic = (unsigned)input * 2 + publish_active;
    if (cp_nav_diagnostic_changed(&s->position_diagnostic, diagnostic, now)) {
        cp_log_printf("navigation stage=position-filter input=%s stored=%s publication=%s\n",
                      cp_nav_fix_diagnostic_name(input),
                      input == CP_NAV_FIX_FRESH ? "valid" : "invalid",
                      publish_active ? "enabled" : "deferred");
    }
    struct cp_nav_fix value = {0};
    if (fix && fix->valid && fix->source_epoch && now >= fix->observed_ms &&
        now - fix->observed_ms <= CP_NAV_FRESH_MS) {
        value = *fix;
    }
    if (s->fix.valid == value.valid && s->fix.source_epoch == value.source_epoch &&
        s->fix.observed_ms == value.observed_ms && s->fix.latitude_e7 == value.latitude_e7 &&
        s->fix.longitude_e7 == value.longitude_e7 && s->fix.course_mdeg == value.course_mdeg &&
        s->fix.speed_mm_s == value.speed_mm_s) {
        return;
    }
    s->fix = value;
    /* Do not break the existing route-zero debounce or replace a sticky full
     * snapshot with a position-only frame. Nothing publishes before guidance. */
    if (s->have_update && s->emitted_route_state == IAP2_RGD_ROUTE_SET && !s->zero_started_ms) {
        write_snapshot(s, NULL, 0);
    }
}
