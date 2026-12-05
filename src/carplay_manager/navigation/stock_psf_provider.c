#include "../../common/navigation/stock_psf_provider.h"
#include "../../common/navigation/nav_context.h"
#include "../../common/navigation/map_diagnostics.h"
#include "../../common/async_log.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sched.h>

enum { MAP_RESULT_OWNERS = 3 };
enum {
    MAP_DIAG_INELIGIBLE = CR_MAP_MATCHED + 1,
    MAP_DIAG_DATABASE_UNAVAILABLE,
    MAP_DIAG_PROJECTION_FAILED,
    MAP_DIAG_GRAPH_UNAVAILABLE,
    MAP_DIAG_SCENE_FAILED,
    MAP_DIAG_REGION_AMBIGUOUS
};
typedef struct {
    cr_nav_snapshot_t source;
    cr_stock_psf_scene_t scene;
    cr_map_road_match_t road;
    unsigned present, valid;
} map_result_t;
struct cr_stock_psf_provider {
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t wake;
    unsigned stop, have_request, result_cursor, trace_request;
    uint64_t sequence, started, completed, trace_after_ms;
    cr_nav_snapshot_t request;
    map_result_t results[MAP_RESULT_OWNERS];
    /* Only the owning transport thread reads/writes this mirror. It survives a worker
     * mutex handoff, with the original acquisition lease. */
    map_result_t published[MAP_RESULT_OWNERS];
    cr_map_diagnostic_t scene_diagnostic;
};
enum {
    MAP_SOURCE_RETRY_MS = 5000,
    MAP_CATALOG_RETRY_MS = 60000,
    MAP_WORKER_PRIORITY = 5,
    MAP_AREA_MARGIN_M = 40,
    MAP_REGION_CACHE = 3,
    MAP_REGION_CANDIDATES = 8
};
typedef struct {
    cr_stock_psf_t *reader;
    cr_stock_psf_area_t area;
    size_t index;
    uint64_t used;
} map_region_t;
static void free_region(map_region_t *region) {
    cr_stock_psf_area_free(&region->area);
    cr_stock_psf_close(region->reader);
    memset(region, 0, sizeof(*region));
}
static map_region_t *region_reader(const cr_stock_psf_catalog_t *catalog, map_region_t *regions,
                                   size_t index, uint64_t sequence) {
    map_region_t *oldest = regions;
    for (unsigned i = 0; i < MAP_REGION_CACHE; ++i) {
        map_region_t *region = regions + i;
        if (region->reader && region->index == index) {
            region->used = sequence;
            return region;
        }
        if (!region->reader || (oldest->reader && region->used < oldest->used)) {
            oldest = region;
        }
    }
    cr_stock_psf_t *reader = cr_stock_psf_catalog_open(catalog, index);
    if (!reader) {
        return NULL;
    }
    free_region(oldest);
    oldest->reader = reader;
    oldest->index = index;
    oldest->used = sequence;
    cr_stock_psf_open_timing_t timing;
    cr_stock_psf_open_timing(reader, &timing);
    cp_log_printf(
        "map: database-open region=%u discovery_ms=%llu read_ms=%llu open_ms=%llu "
        "allocate_ms=%llu schema_read_ms=%llu schema_parse_ms=%llu index_read_ms=%llu "
        "index_parse_ms=%llu sort_ms=%llu read_calls=%llu read_bytes=%llu rows=%u pages=%u\n",
        (unsigned)index, (unsigned long long)timing.discovery_ms,
        (unsigned long long)timing.read_ms, (unsigned long long)timing.open_ms,
        (unsigned long long)timing.allocate_ms, (unsigned long long)timing.schema_read_ms,
        (unsigned long long)timing.schema_parse_ms, (unsigned long long)timing.index_read_ms,
        (unsigned long long)timing.index_parse_ms, (unsigned long long)timing.sort_ms,
        (unsigned long long)timing.read_calls, (unsigned long long)timing.read_bytes,
        (unsigned)timing.index_rows, (unsigned)timing.index_pages);
    return oldest;
}
static uint64_t now_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t)
               ? 0
               : (uint64_t)t.tv_sec * 1000u + (unsigned)t.tv_nsec / 1000000u;
}
static int same_position(const cr_nav_snapshot_t *a, const cr_nav_snapshot_t *b) {
    return a->route_generation == b->route_generation &&
           a->maneuver_generation == b->maneuver_generation && a->fix.valid == b->fix.valid &&
           a->fix.source_epoch == b->fix.source_epoch && a->fix.observed_ms == b->fix.observed_ms &&
           a->fix.latitude_e7 == b->fix.latitude_e7 && a->fix.longitude_e7 == b->fix.longitude_e7 &&
           a->fix.course_mdeg == b->fix.course_mdeg && a->fix.speed_mm_s == b->fix.speed_mm_s;
}
static int same(const cr_nav_snapshot_t *a, const cr_nav_snapshot_t *b) {
    return same_position(a, b) && a->distance_ms == b->distance_ms &&
           a->distance_m == b->distance_m && a->flags == b->flags &&
           a->maneuver.icon == b->maneuver.icon &&
           a->maneuver.exit_angle == b->maneuver.exit_angle &&
           a->maneuver.junction_angle_count == b->maneuver.junction_angle_count &&
           a->maneuver.junction_angle_count >= 0 &&
           a->maneuver.junction_angle_count <= MAX_JUNCTION_ANGLES &&
           !memcmp(a->maneuver.junction_angles, b->maneuver.junction_angles,
                   (size_t)a->maneuver.junction_angle_count * sizeof(float));
}
/* Reuse only during an outstanding validation, within the original lease.
 * A completed refusal replaces the old slot and revokes the scene. */
static int compatible_scene(const map_result_t *slot, const cr_nav_snapshot_t *source,
                            uint64_t now) {
    if (!cr_nav_evidence_fresh(&slot->source, now) || !cr_nav_evidence_fresh(source, now) ||
        slot->source.fix.source_epoch != source->fix.source_epoch) {
        return 0;
    }
    cr_nav_snapshot_t previous = slot->source;
    previous.fix = source->fix;
    previous.distance_ms = source->distance_ms;
    previous.distance_m = source->distance_m;
    if (!same(&previous, source) ||
        abs(slot->source.distance_m - source->distance_m) > CR_MAP_POSITION_TOLERANCE_M) {
        return 0;
    }
    int32_t ax, ay, bx, by;
    if (!cr_stock_psf_project(slot->source.fix.latitude_e7, slot->source.fix.longitude_e7, &ax,
                              &ay) ||
        !cr_stock_psf_project(source->fix.latitude_e7, source->fix.longitude_e7, &bx, &by)) {
        return 0;
    }
    double scale =
        cos(source->fix.latitude_e7 / (double)CP_NAV_COORD_SCALE * 3.14159265358979323846 / 180);
    double heading =
        fabs((double)slot->source.fix.course_mdeg - source->fix.course_mdeg) / CP_NAV_COURSE_SCALE;
    heading = fmin(heading, 360 - heading);
    return hypot((double)ax - bx, (double)ay - by) * scale <= CR_MAP_POSITION_TOLERANCE_M &&
           heading <= CR_MAP_COURSE_TOLERANCE_DEG;
}
static int covered(const cr_stock_psf_area_t *area, cr_map_point_t p, double distance) {
    const double *b = area->graph.bounds;
    double margin = distance + MAP_AREA_MARGIN_M;
    return area->graph.count && p.x - b[0] > margin && p.y - b[1] > margin && b[2] - p.x > margin &&
           b[3] - p.y > margin;
}
static void log_road_stage(const char *stage, const cr_nav_snapshot_t *s, uint64_t sequence,
                           const char *result, const char *detail, unsigned road_class) {
    cp_log_printf("map: road stage=%s seq=%llu route=%llu maneuver=%llu epoch=%llu fix_ms=%llu "
                  "result=%s detail=\"%s\" class=%u\n",
                  stage, (unsigned long long)sequence, (unsigned long long)s->route_generation,
                  (unsigned long long)s->maneuver_generation,
                  (unsigned long long)s->fix.source_epoch, (unsigned long long)s->fix.observed_ms,
                  result, detail, road_class);
}
static void log_match_refusal(const cr_map_guidance_t *g, const cr_map_match_trace_t *trace,
                              uint64_t sequence) {
    static const char *const checks[CR_MAP_CHECK_COUNT] = {
        "none",         "lookahead-limit",    "distance-delta", "branch-limit",
        "branch-count", "no-compatible-exit", "side-angles"};
    char branches[1024] = "";
    size_t used = 0;
    for (unsigned i = 0; i < trace->branch_count; ++i) {
        const cr_map_branch_trace_t *b = &trace->branches[i];
        int n = snprintf(branches + used, sizeof(branches) - used, "%s%u/%.1f/%u/%s", i ? "," : "",
                         (unsigned)b->edge_id, b->angle_deg, b->road_class,
                         b->incoming          ? "in"
                         : b->exit_compatible ? "exit-ok"
                                              : "other");
        if (n < 0 || (size_t)n >= sizeof(branches) - used) {
            break;
        }
        used += (size_t)n;
    }
    unsigned sides = (unsigned)g->maneuver.junction_angle_count;
    cp_log_printf("map: refusal seq=%llu route=%llu maneuver=%llu check=%s "
                  "mono_ms=%llu fix_age_ms=%llu distance_age_ms=%llu course_deg=%.1f "
                  "speed_m_s=%.1f phone_m=%.1f psf_m=%.1f limit_m=%.1f "
                  "phone_exit_deg=%.1f phone_side_count=%u phone_sides_deg=[%.1f,%.1f] "
                  "psf_node=%u passed_junctions=%u psf_branches=[%s]\n",
                  (unsigned long long)sequence, (unsigned long long)g->route_generation,
                  (unsigned long long)g->maneuver_generation, checks[trace->check],
                  (unsigned long long)g->now_ms, (unsigned long long)(g->now_ms - g->fix_ms),
                  (unsigned long long)(g->now_ms - g->distance_ms), g->course_deg, g->speed_m_s,
                  g->distance_m, trace->map_distance_m, trace->distance_tolerance_m,
                  g->maneuver.exit_angle, sides, g->maneuver.junction_angles[0],
                  sides > 1 ? g->maneuver.junction_angles[1] : 0.0, (unsigned)trace->node_id,
                  trace->passed_junctions, branches);
}
static void *worker(void *context) {
    cr_stock_psf_provider_t *p = context;
#ifdef __QNX__
    struct sched_param scheduling;
    memset(&scheduling, 0, sizeof(scheduling));
    scheduling.sched_priority = MAP_WORKER_PRIORITY;
    if (pthread_setschedparam(pthread_self(), SCHED_RR, &scheduling)) {
        cp_log_puts("map: worker priority unavailable; assistance declined");
        return NULL;
    }
#endif
    cr_stock_psf_catalog_t *catalog = NULL;
    map_region_t regions[MAP_REGION_CACHE] = {0};
    int refresh = 0;
    uint64_t retry = 0;
    int reported = -1;
    cr_map_diagnostic_t diagnostic = {0}, road_diagnostic = {0};
    uint64_t refusal_at[CR_MAP_CHECK_COUNT] = {0};
    uint64_t target_trace_after = 0;
    for (;;) {
        pthread_mutex_lock(&p->mutex);
        while (!p->stop && (!p->have_request || p->completed == p->sequence)) {
            pthread_cond_wait(&p->wake, &p->mutex);
        }
        if (p->stop) {
            pthread_mutex_unlock(&p->mutex);
            break;
        }
        cr_nav_snapshot_t source = p->request;
        uint64_t sequence = p->sequence;
        unsigned trace_request = p->trace_request;
        p->started = sequence;
        pthread_mutex_unlock(&p->mutex);
        cr_stock_psf_scene_t result = {0};
        cr_map_road_match_t road = {0};
        int road_checked = 0;
        int valid = 0;
        const char *outcome = "map: lookup input ineligible";
        unsigned outcome_code = MAP_DIAG_INELIGIBLE;
        uint64_t now = now_ms();
        if (trace_request) {
            log_road_stage("worker", &source, sequence,
                           cr_map_diagnostic_time(source.fix.observed_ms, now), "", 0);
        }
        int junction_eligible =
            cr_nav_evidence_fresh(&source, now) && (source.flags & CR_NAV_HAS_EXIT) &&
            (source.maneuver.icon == ICON_TURN || source.maneuver.icon == ICON_APPROACH) &&
            source.distance_m <= CR_MAP_MAX_LOOKAHEAD_M;
        double lookahead = junction_eligible ? source.distance_m : 0;
        if (cr_nav_position_fresh(&source, now)) {
            if ((!catalog || refresh) && now >= retry) {
                log_road_stage("open", &source, sequence, "begin", "", 0);
                for (unsigned i = 0; i < MAP_REGION_CACHE; ++i) {
                    free_region(regions + i);
                }
                cr_stock_psf_catalog_free(catalog);
                uint64_t start = now_ms();
                catalog = cr_stock_psf_catalog_scan_stock();
                now = now_ms();
                refresh = 0;
                retry = now + (catalog ? MAP_CATALOG_RETRY_MS : MAP_SOURCE_RETRY_MS);
                log_road_stage("open", &source, sequence, catalog ? "ready" : "unavailable", "", 0);
                cp_log_printf("map: catalog regions=%u discovery_ms=%llu truncated=0x%x\n",
                              (unsigned)cr_stock_psf_catalog_count(catalog),
                              (unsigned long long)(now - start),
                              cr_stock_psf_catalog_truncated(catalog));
                int state = catalog != NULL;
                if (state != reported) {
                    cp_log_puts(state ? "map: compatible PSF database ready"
                                      : "map: compatible PSF database unavailable");
                    reported = state;
                }
            }
            outcome = "map: lookup database unavailable";
            outcome_code = MAP_DIAG_DATABASE_UNAVAILABLE;
            if (catalog) {
                size_t candidates[MAP_REGION_CANDIDATES], count = 0;
                size_t total = cr_stock_psf_catalog_count(catalog);
                for (size_t i = 0; i < total && count <= MAP_REGION_CANDIDATES; ++i) {
                    if (cr_stock_psf_catalog_covers(catalog, i, &source.fix, lookahead)) {
                        if (count < MAP_REGION_CANDIDATES) {
                            candidates[count] = i;
                        }
                        ++count;
                    }
                }
                int32_t x, y;
                if (!cr_stock_psf_project(source.fix.latitude_e7, source.fix.longitude_e7, &x,
                                          &y)) {
                    outcome = "map: lookup position projection failed";
                    outcome_code = MAP_DIAG_PROJECTION_FAILED;
                } else if (count > MAP_REGION_CANDIDATES) {
                    outcome = "map: lookup too many covering PSF regions";
                    outcome_code = MAP_DIAG_REGION_AMBIGUOUS;
                } else {
                    outcome = count ? "map: lookup local graph unavailable"
                                    : "map: position outside PSF coverage";
                    outcome_code = MAP_DIAG_GRAPH_UNAVAILABLE;
                    refresh = count == 0;
                    unsigned road_matches = 0, junction_matches = 0;
                    int road_ambiguous = 0, junction_ambiguous = 0, changed_file = 0;
                    for (size_t i = 0; i < count; ++i) {
                        size_t index = candidates[i];
                        if (!cr_stock_psf_catalog_current(catalog, index)) {
                            refresh = changed_file = 1;
                            retry = 0;
                            break;
                        }
                        map_region_t *region = region_reader(catalog, regions, index, sequence);
                        if (!region) {
                            /* A covering index could not be reopened. Retry the
                             * catalog before trusting a different source. */
                            refresh = changed_file = 1;
                            break;
                        }
                        cr_stock_psf_area_t *area = &region->area;
                        cr_map_point_t position = {
                            (x - (double)area->origin_x) * area->ground_scale,
                            (y - (double)area->origin_y) * area->ground_scale};
                        if (!covered(area, position, lookahead)) {
                            cr_stock_psf_area_free(area);
                            if (!cr_stock_psf_query(region->reader, &source.fix, lookahead, area)) {
                                continue;
                            }
                            position = (cr_map_point_t){0, 0};
                        }
                        cr_map_guidance_t guidance = {0};
                        guidance.active = 1;
                        guidance.has_exit_angle = !!(source.flags & CR_NAV_HAS_EXIT);
                        guidance.has_junction_angles = !!(source.flags & CR_NAV_HAS_SIDES);
                        guidance.fix_valid = source.fix.valid;
                        guidance.now_ms = now_ms();
                        guidance.fix_ms = source.fix.observed_ms;
                        guidance.distance_ms = source.distance_ms;
                        guidance.route_generation = source.route_generation;
                        guidance.maneuver_generation = source.maneuver_generation;
                        guidance.maneuver = source.maneuver;
                        guidance.position = position;
                        guidance.course_deg = (double)source.fix.course_mdeg / CP_NAV_COURSE_SCALE;
                        guidance.speed_m_s = (double)source.fix.speed_mm_s / CP_NAV_SPEED_SCALE;
                        guidance.distance_m = source.distance_m;
                        cr_map_road_match_t candidate = cr_map_match_road(&area->graph, &guidance);
                        if (!road_checked ||
                            (candidate.reason == CR_MAP_MATCHED && !road_matches)) {
                            road = candidate;
                        }
                        road_checked = 1;
                        road_matches += candidate.reason == CR_MAP_MATCHED;
                        road_ambiguous |= candidate.reason == CR_MAP_AMBIGUOUS_POSITION;
                        cr_map_match_trace_t trace = {0};
                        cr_map_match_t match = {.reason = CR_MAP_UNSUPPORTED_MANEUVER};
                        if (junction_eligible) {
                            match = cr_map_match_traced(&area->graph, &guidance, &trace);
                            if (trace.check != CR_MAP_CHECK_NONE &&
                                guidance.now_ms >= refusal_at[trace.check]) {
                                log_match_refusal(&guidance, &trace, sequence);
                                refusal_at[trace.check] =
                                    guidance.now_ms + CR_MAP_DIAGNOSTIC_INTERVAL_MS;
                            }
                        }
                        static const char *const reasons[] = {
                            "map: lookup no guidance",
                            "map: lookup stale evidence",
                            "map: lookup unsupported maneuver",
                            "map: lookup invalid graph",
                            "map: lookup position or course unsuitable",
                            "map: lookup ambiguous position",
                            "map: lookup no junction",
                            "map: lookup distance mismatch",
                            "map: lookup topology mismatch",
                            "map: lookup ambiguous maneuver",
                            "map: lookup matched"};
                        if (!junction_matches) {
                            outcome = reasons[match.reason];
                            outcome_code = (unsigned)match.reason;
                        }
                        junction_ambiguous |= match.reason == CR_MAP_AMBIGUOUS_MANEUVER ||
                                              match.reason == CR_MAP_AMBIGUOUS_POSITION;
                        if (match.reason != CR_MAP_MATCHED || ++junction_matches != 1) {
                            continue;
                        }
                        if (trace.passed_junctions && guidance.now_ms >= target_trace_after) {
                            cp_log_printf("map: target junction seq=%llu route=%llu maneuver=%llu "
                                          "node=%u phone_m=%.1f psf_m=%.1f passed_junctions=%u\n",
                                          (unsigned long long)sequence,
                                          (unsigned long long)source.route_generation,
                                          (unsigned long long)source.maneuver_generation,
                                          (unsigned)match.node_id, guidance.distance_m,
                                          match.distance_m, trace.passed_junctions);
                            target_trace_after = guidance.now_ms + CR_MAP_DIAGNOSTIC_INTERVAL_MS;
                        }
                        valid = cr_stock_psf_scene_build(area, &match, &source, &result);
                        if (valid && trace.branch_count == CR_PSF_SPLIT_BRANCHES + 1) {
                            cr_stock_psf_lane_split_t split;
                            if (cr_stock_psf_lane_split(region->reader, area, &match, &split)) {
                                cr_stock_psf_scene_lane_split(&result, &split, &trace, &source);
                            }
                        }
                        if (!valid) {
                            outcome = "map: lookup scene construction failed";
                            outcome_code = MAP_DIAG_SCENE_FAILED;
                        }
                    }
                    if (road_matches > 1 || road_ambiguous || changed_file) {
                        memset(&road, 0, sizeof(road));
                        road.reason = CR_MAP_AMBIGUOUS_POSITION;
                    }
                    if (junction_matches > 1 || junction_ambiguous || changed_file) {
                        valid = 0;
                        memset(&result, 0, sizeof(result));
                        outcome = changed_file ? "map: covering PSF region unavailable"
                                               : "map: lookup ambiguous PSF region";
                        outcome_code = changed_file ? MAP_DIAG_DATABASE_UNAVAILABLE
                                                    : MAP_DIAG_REGION_AMBIGUOUS;
                    }
                }
            }
        }

        if (cr_map_diagnostic_changed(&diagnostic, outcome_code, now_ms())) {
            cp_log_puts(outcome);
        }
        unsigned road_code = road_checked ? (unsigned)road.reason : outcome_code;
        if (road_checked && road.reason == CR_MAP_MATCHED) {
            road_code = MAP_DIAG_REGION_AMBIGUOUS + 1 + road.road_class;
        }
        static const char *const position_reasons[] = {"no guidance",
                                                       "stale position",
                                                       "unsupported",
                                                       "invalid graph",
                                                       "position or course unsuitable",
                                                       "ambiguous position"};
        const char *road_detail = road_checked && road.reason <= CR_MAP_AMBIGUOUS_POSITION
                                      ? position_reasons[road.reason]
                                      : outcome;
        if (cr_map_diagnostic_changed(&road_diagnostic, road_code, now_ms())) {
            if (road_checked && road.reason == CR_MAP_MATCHED) {
                cp_log_printf("map: road verified class=%u\n", road.road_class);
            } else if (road_checked && road.reason <= CR_MAP_AMBIGUOUS_POSITION) {
                cp_log_printf("map: road refused: %s\n", road_detail);
            } else {
                cp_log_printf("map: road unavailable: %s\n", outcome);
            }
        }
        pthread_mutex_lock(&p->mutex);
        p->completed = sequence;
        int latest = sequence == p->sequence;
        int fresh = cr_nav_position_fresh(&source, now_ms());
        /* A distance or geometry update may supersede the junction request
         * while the worker is reading PSF. The exact same fix still proves
         * the current road. A newer fix or owner cannot reuse that result. */
        int cache = fresh && (latest || (road_checked && road.reason == CR_MAP_MATCHED &&
                                         same_position(&p->request, &source)));
        if (cache) {
            map_result_t *slot = NULL;
            for (unsigned i = 0; i < MAP_RESULT_OWNERS; ++i) {
                if (p->results[i].present &&
                    p->results[i].source.route_generation == source.route_generation &&
                    p->results[i].source.maneuver_generation == source.maneuver_generation) {
                    slot = p->results + i;
                }
            }
            if (!slot) {
                for (unsigned i = 0; i < MAP_RESULT_OWNERS; ++i) {
                    if (!p->results[i].present) {
                        slot = p->results + i;
                        break;
                    }
                }
            }
            if (!slot) {
                slot = p->results + p->result_cursor;
                p->result_cursor = (p->result_cursor + 1) % MAP_RESULT_OWNERS;
            }
            slot->source = source;
            slot->scene = result;
            slot->road = road;
            cr_nav_snapshot_t compatible = source;
            compatible.distance_ms = p->request.distance_ms;
            slot->valid = valid && (latest || same(&compatible, &p->request));
            slot->present = 1;
        }
        pthread_mutex_unlock(&p->mutex);
        if (trace_request) {
            const char *publication = !fresh                                          ? "expired"
                                      : !cache                                        ? "superseded"
                                      : road_checked && road.reason == CR_MAP_MATCHED ? "verified"
                                                                                      : "refused";
            log_road_stage("complete", &source, sequence, publication,
                           road_checked && road.reason == CR_MAP_MATCHED ? "matched" : road_detail,
                           road.road_class);
        }
    }
    for (unsigned i = 0; i < MAP_REGION_CACHE; ++i) {
        free_region(regions + i);
    }
    cr_stock_psf_catalog_free(catalog);
    return NULL;
}
cr_stock_psf_provider_t *cr_stock_psf_provider_create(void) {
    cr_stock_psf_provider_t *p = calloc(1, sizeof(*p));
    if (!p) {
        return NULL;
    }
    if (pthread_mutex_init(&p->mutex, NULL)) {
        free(p);
        return NULL;
    }
    if (pthread_cond_init(&p->wake, NULL)) {
        pthread_mutex_destroy(&p->mutex);
        free(p);
        return NULL;
    }
    if (pthread_create(&p->thread, NULL, worker, p)) {
        pthread_cond_destroy(&p->wake);
        pthread_mutex_destroy(&p->mutex);
        free(p);
        return NULL;
    }
    return p;
}
void cr_stock_psf_provider_destroy(cr_stock_psf_provider_t *p) {
    if (!p) {
        return;
    }
    pthread_mutex_lock(&p->mutex);
    p->stop = 1;
    pthread_cond_signal(&p->wake);
    pthread_mutex_unlock(&p->mutex);
    pthread_join(p->thread, NULL);
    pthread_cond_destroy(&p->wake);
    pthread_mutex_destroy(&p->mutex);
    free(p);
}
void cr_stock_psf_provider_submit(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *source,
                                  uint64_t now) {
    if (!p || !source || !cr_nav_position_fresh(source, now) || pthread_mutex_trylock(&p->mutex)) {
        return;
    }
    if (!p->have_request || !same(&p->request, source)) {
        for (unsigned i = 0; i < MAP_RESULT_OWNERS; ++i) {
            map_result_t *slot = p->results + i;
            if (!slot->present) {
                continue;
            }
            cr_nav_snapshot_t geometry = slot->source;
            geometry.fix = source->fix;
            geometry.distance_ms = source->distance_ms;
            geometry.distance_m = source->distance_m;
            int changed_geometry =
                slot->source.maneuver_generation == source->maneuver_generation &&
                !same(&geometry, source);
            if (changed_geometry || !cr_nav_position_fresh(&slot->source, now) ||
                slot->source.route_generation != source->route_generation ||
                slot->source.fix.source_epoch != source->fix.source_epoch) {
                memset(slot, 0, sizeof(*slot));
            }
        }
        if (p->trace_request && p->started != p->sequence) {
            log_road_stage("complete", &p->request, p->sequence, "superseded-before-worker", "", 0);
        }
        p->request = *source;
        p->have_request = 1;
        ++p->sequence;
        p->trace_request = now >= p->trace_after_ms;
        if (p->trace_request) {
            p->trace_after_ms = now + CR_MAP_DIAGNOSTIC_INTERVAL_MS;
            log_road_stage("enqueue", source, p->sequence, "accepted", "", 0);
        }
        pthread_cond_signal(&p->wake);
    }
    pthread_mutex_unlock(&p->mutex);
}
int cr_stock_psf_provider_get(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *source,
                              uint64_t now, cr_stock_psf_scene_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!p || !source || !cr_nav_evidence_fresh(source, now)) {
        return 0;
    }
    int busy = pthread_mutex_trylock(&p->mutex) != 0;
    int pending = 1;
    if (!busy) {
        pending = p->completed != p->sequence;
        memcpy(p->published, p->results, sizeof(p->published));
        pthread_mutex_unlock(&p->mutex);
    }
    int valid = 0;
    for (unsigned i = 0; i < MAP_RESULT_OWNERS; ++i) {
        const map_result_t *slot = p->published + i;
        if (slot->present && slot->valid &&
            (same(&slot->source, source) || (pending && compatible_scene(slot, source, now)))) {
            *out = slot->scene;
            valid = 1;
            break;
        }
    }
    unsigned status = valid ? (busy ? 1u : 0u) : (busy ? 2u : pending ? 3u : 4u);
    if (cr_map_diagnostic_changed(&p->scene_diagnostic, status, now)) {
        static const char *const reasons[] = {"matched", "retained-mutex-busy", "mutex-no-lease",
                                              "pending-no-compatible-lease", "completed-no-match"};
        cp_log_printf(
            "map: scene-result reason=%s route=%llu maneuver=%llu epoch=%llu fix_ms=%llu\n",
            reasons[status], (unsigned long long)source->route_generation,
            (unsigned long long)source->maneuver_generation,
            (unsigned long long)source->fix.source_epoch,
            (unsigned long long)source->fix.observed_ms);
    }
    return valid;
}

int cr_stock_psf_provider_road(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *source,
                               uint64_t now, cr_stock_road_style_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!p || !cr_nav_position_fresh(source, now) || pthread_mutex_trylock(&p->mutex)) {
        return 0;
    }
    for (unsigned i = 0; i < MAP_RESULT_OWNERS; ++i) {
        const map_result_t *slot = p->results + i;
        if (slot->present && slot->road.reason == CR_MAP_MATCHED &&
            same_position(&slot->source, source)) {
            out->valid = 1;
            out->road_class = slot->road.road_class;
            out->route_generation = source->route_generation;
            out->maneuver_generation = source->maneuver_generation;
            out->source_epoch = source->fix.source_epoch;
            out->fix_ms = source->fix.observed_ms;
            break;
        }
    }
    pthread_mutex_unlock(&p->mutex);
    return out->valid;
}
