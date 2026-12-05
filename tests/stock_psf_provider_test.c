#define _DARWIN_C_SOURCE
/* The worker and publication code are production source. Only the filesystem
 * discovery boundary selects a user-provided local fixture in this test. */
#include "../src/maneuver_render/stock_psf.h"
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
static const char *fixture;
static unsigned opens, queries;
static pthread_mutex_t query_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t query_ready = PTHREAD_COND_INITIALIZER;
static int pause_query, query_entered;
static cr_stock_psf_catalog_t *fixture_open(void) {
    __sync_fetch_and_add(&opens, 1);
    return cr_stock_psf_catalog_scan(&fixture, 1);
}
static int fixture_query(cr_stock_psf_t *reader, const struct cp_nav_fix *fix, double distance,
                         cr_stock_psf_area_t *out) {
    __sync_fetch_and_add(&queries, 1);
    pthread_mutex_lock(&query_mutex);
    query_entered = 1;
    while (pause_query) {
        pthread_cond_wait(&query_ready, &query_mutex);
    }
    pthread_mutex_unlock(&query_mutex);
    return cr_stock_psf_query(reader, fix, distance, out);
}
#define cr_stock_psf_query fixture_query
#define cr_stock_psf_catalog_scan_stock fixture_open
#include "../src/carplay_manager/navigation/stock_psf_provider.c"
#undef cr_stock_psf_catalog_scan_stock
#undef cr_stock_psf_query
static char refusal_log[1024];
static char road_log[1024];
int cp_log_printf(const char *format, ...) {
    if (!strncmp(format, "map: refusal ", sizeof("map: refusal ") - 1)) {
        va_list args;
        va_start(args, format);
        vsnprintf(refusal_log, sizeof(refusal_log), format, args);
        va_end(args);
    }
    if (!strncmp(format, "map: road stage=", sizeof("map: road stage=") - 1)) {
        va_list args;
        va_start(args, format);
        vsnprintf(road_log, sizeof(road_log), format, args);
        va_end(args);
    }
    return 0;
}
int cp_log_puts(const char *s) {
    (void)s;
    return 0;
}
static cr_nav_snapshot_t snapshot(void) {
    cr_nav_snapshot_t s = {0};
    s.route_generation = 7;
    s.maneuver_generation = 8;
    s.flags = CR_NAV_FLAGS_ALL;
    s.distance_ms = now_ms();
    s.distance_m = 30;
    s.fix = (struct cp_nav_fix){1, s.distance_ms, 569499905, 241002608, 330642, 10000, 1};
    s.maneuver.icon = ICON_TURN;
    s.maneuver.exit_angle = 3;
    s.maneuver.junction_angle_count = 1;
    s.maneuver.junction_angles[0] = 88;
    return s;
}
static int wait_result(cr_stock_psf_provider_t *p, cr_nav_snapshot_t *s,
                       cr_stock_psf_scene_t *out) {
    uint64_t start = now_ms();
    while (now_ms() - start < 5000) {
        cr_stock_psf_provider_submit(p, s, now_ms());
        if (cr_stock_psf_provider_get(p, s, now_ms(), out)) {
            return 1;
        }
        if (!cr_nav_evidence_fresh(s, now_ms())) {
            *s = snapshot();
        }
        struct timespec pause = {0, 1000000};
        nanosleep(&pause, NULL);
    }
    return 0;
}
static void wait_completed(cr_stock_psf_provider_t *p) {
    uint64_t start = now_ms();
    for (;;) {
        pthread_mutex_lock(&p->mutex);
        int done = p->completed == p->sequence;
        pthread_mutex_unlock(&p->mutex);
        if (done) {
            return;
        }
        assert(now_ms() - start < 5000);
        struct timespec pause = {0, 1000000};
        nanosleep(&pause, NULL);
    }
}
static void submit_latest(cr_stock_psf_provider_t *p, const cr_nav_snapshot_t *s) {
    uint64_t start = now_ms();
    for (;;) {
        cr_stock_psf_provider_submit(p, s, now_ms());
        pthread_mutex_lock(&p->mutex);
        int accepted = p->have_request && same(&p->request, s);
        pthread_mutex_unlock(&p->mutex);
        if (accepted) {
            return;
        }
        assert(now_ms() - start < 5000);
    }
}
static void verify_regions(int overlap) {
    cr_stock_psf_catalog_t *catalog = cr_stock_psf_catalog_scan(&fixture, 1);
    assert(cr_stock_psf_catalog_count(catalog) == (overlap ? 3u : 2u));
    cr_stock_psf_catalog_free(catalog);
    cr_stock_psf_provider_t *provider = cr_stock_psf_provider_create();
    assert(provider);
    for (unsigned step = 0; step < 4; ++step) {
        cr_nav_snapshot_t input = snapshot();
        input.maneuver_generation += step;
        if (step == 1) {
            input.fix.latitude_e7 = 552213669;
            input.fix.longitude_e7 = 254391642;
            input.fix.course_mdeg = 198435;
            input.distance_m = 10;
            input.maneuver.exit_angle = 45;
            input.maneuver.junction_angles[0] = 0;
        } else if (step == 2) {
            input.fix.latitude_e7 = input.fix.longitude_e7 = 0;
        }
        submit_latest(provider, &input);
        wait_completed(provider);
        cr_stock_psf_scene_t scene;
        cr_stock_road_style_t road;
        int matched = cr_stock_psf_provider_get(provider, &input, now_ms(), &scene);
        int styled = cr_stock_psf_provider_road(provider, &input, now_ms(), &road);
        int expected = step == 1 || (step != 2 && !overlap);
        assert(matched == expected && styled == expected);
        if (step == 1) {
            assert(scene.node_id == 0x90b96e && scene.lane_fallback.count == 2);
        }
    }
    cr_stock_psf_provider_destroy(provider);
}
/* An unreadable subtree is reported but cannot hide readable regions. */
static void verify_partial_discovery(void) {
    char root[] = "/tmp/psf-catalog.XXXXXX", locked[sizeof(root) + sizeof("/locked")];
    assert(mkdtemp(root));
    snprintf(locked, sizeof(locked), "%s/locked", root);
    assert(!mkdir(locked, 0));
    const char *roots[] = {root, fixture};
    cr_stock_psf_catalog_t *catalog = cr_stock_psf_catalog_scan(roots, 2);
    assert(cr_stock_psf_catalog_count(catalog) >= 1u);
    assert(geteuid() == 0 ||
           (cr_stock_psf_catalog_truncated(catalog) & CR_STOCK_PSF_CATALOG_UNREADABLE));
    cr_stock_psf_catalog_free(catalog);
    assert(!rmdir(locked) && !rmdir(root));
}
int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    fixture = argv[1];
    verify_partial_discovery();
    if (argc == 3) {
        verify_regions(!strcmp(argv[2], "overlap"));
        puts("PSF regions: discovery, selection, cache switch, or overlap refusal passed");
        return 0;
    }
    cr_stock_psf_provider_t *p = cr_stock_psf_provider_create();
    assert(p);
    cr_nav_snapshot_t s = snapshot();
    cr_stock_psf_scene_t out;
    assert(!cr_stock_psf_provider_get(p, &s, now_ms(), &out) && !out.key);
    assert(wait_result(p, &s, &out));
    assert(out.key && out.node_id && out.route_generation == 7);
    assert(__sync_fetch_and_add(&opens, 0) == 1);
    /* Keep a fresh matched scene while a nearby fix is awaiting validation. */
    cr_nav_snapshot_t moving = s;
    moving.fix.latitude_e7++;
    moving.fix.observed_ms++;
    pthread_mutex_lock(&p->mutex);
    uint64_t saved_sequence = p->sequence;
    p->request = moving;
    ++p->sequence;
    pthread_mutex_unlock(&p->mutex);
    assert(cr_stock_psf_provider_get(p, &moving, now_ms() + 1, &out));
    assert(!cr_stock_psf_provider_get(p, &moving, s.fix.observed_ms + CP_NAV_FRESH_MS + 1, &out));
    pthread_mutex_lock(&p->mutex);
    p->sequence = saved_sequence;
    p->request = s;
    pthread_mutex_unlock(&p->mutex);
    /* Different live owners can retain independent validated results. */
    cr_nav_snapshot_t paired = s;
    paired.maneuver_generation++;
    submit_latest(p, &paired);
    wait_completed(p);
    assert(cr_stock_psf_provider_get(p, &s, now_ms(), &out));
    assert(cr_stock_psf_provider_get(p, &paired, now_ms(), &out));
    for (unsigned i = 0; i < 4; ++i) {
        paired.distance_ms = paired.fix.observed_ms = now_ms();
        paired.distance_m = 30 + (i % 2);
        submit_latest(p, &paired);
        wait_completed(p);
        assert(cr_stock_psf_provider_get(p, &s, now_ms(), &out));
        assert(cr_stock_psf_provider_get(p, &paired, now_ms(), &out));
    }
    paired.fix.source_epoch++;
    submit_latest(p, &paired);
    wait_completed(p);
    assert(!cr_stock_psf_provider_get(p, &s, now_ms(), &out));
    assert(wait_result(p, &s, &out));
    assert(!cr_stock_psf_provider_get(p, &s, s.fix.observed_ms + CP_NAV_FRESH_MS + 1, &out) &&
           !out.key);
    cr_nav_snapshot_t other = s;
    ++other.maneuver_generation;
    assert(!cr_stock_psf_provider_get(p, &other, now_ms(), &out) && !out.key);
    other = s;
    other.fix.source_epoch++;
    assert(!cr_stock_psf_provider_get(p, &other, now_ms(), &out) && !out.key);
    other = s;
    other.fix.valid = 0;
    assert(!cr_stock_psf_provider_get(p, &other, now_ms(), &out) && !out.key);
    /* The acquired result remains available while the worker holds its mutex. */
    pthread_mutex_lock(&p->mutex);
    assert(cr_stock_psf_provider_get(p, &s, now_ms(), &out));
    assert(!cr_stock_psf_provider_get(p, &s, s.fix.observed_ms + CP_NAV_FRESH_MS + 1, &out));
    cr_stock_psf_provider_submit(p, &s, now_ms());
    pthread_mutex_unlock(&p->mutex);
    other = s;
    other.maneuver.exit_angle = -90;
    submit_latest(p, &other);
    assert(!cr_stock_psf_provider_get(p, &s, now_ms(), &out));
    wait_completed(p);
    assert(!cr_stock_psf_provider_get(p, &other, now_ms(), &out) && !out.key);
    assert(strstr(refusal_log, "map: refusal seq=") &&
           strstr(refusal_log, "check=no-compatible-exit") &&
           strstr(refusal_log, "phone_exit_deg=-90.0") && strstr(refusal_log, "psf_branches=["));
    assert(wait_result(p, &s, &out));
    assert(__sync_fetch_and_add(&opens, 0) == 1);
    /* Moving inside a cached query uses the actual new fix, not its origin. */
    other = s;
    other.fix.latitude_e7 += 3000;
    submit_latest(p, &other);
    wait_completed(p);
    assert(!cr_stock_psf_provider_get(p, &other, now_ms(), &out) && !out.key);
    assert(__sync_fetch_and_add(&queries, 0) == 1);
    /* Straight road styling works without phone angles or fresh distance. */
    other = snapshot();
    other.flags = CR_NAV_ACTIVE;
    other.distance_ms = 0;
    other.distance_m = -1;
    other.maneuver.icon = ICON_APPROACH;
    other.maneuver.exit_angle = 0;
    other.maneuver.junction_angle_count = 0;
    cr_nav_context_t context = {0};
    cr_nav_context_assign(&context, other.route_generation, other.maneuver_generation);
    cr_nav_context_observe(&context, &other, now_ms());
    assert(cr_nav_context_position(&context, now_ms()));
    assert(!cr_nav_context_current(&context, now_ms()));
    assert(cr_nav_context_position(&context, now_ms()));
    submit_latest(p, &other);
    wait_completed(p);
    cr_stock_road_style_t style;
    assert(cr_stock_psf_provider_road(p, &other, now_ms(), &style));
    assert(style.valid && style.road_class == 1 && style.fix_ms == other.fix.observed_ms);
    assert(style.source_epoch == other.fix.source_epoch);
    assert(!cr_stock_psf_provider_get(p, &other, now_ms(), &out));
    cr_nav_snapshot_t refreshed = other;
    refreshed.distance_ms = now_ms();
    refreshed.distance_m = 30;
    assert(cr_stock_psf_provider_road(p, &refreshed, now_ms(), &style));
    assert(style.fix_ms == other.fix.observed_ms);
    submit_latest(p, &refreshed);
    wait_completed(p);
    assert(cr_stock_psf_provider_road(p, &refreshed, now_ms(), &style));
    assert(!cr_stock_psf_provider_road(p, &other, other.fix.observed_ms + CP_NAV_FRESH_MS + 1,
                                       &style));
    assert(!style.valid);
    cr_nav_snapshot_t retired = other;
    retired.fix.source_epoch++;
    assert(!cr_stock_psf_provider_road(p, &retired, now_ms(), &style));
    assert(!cr_nav_context_position(&context, other.fix.observed_ms + CP_NAV_FRESH_MS + 1));
    cr_stock_psf_provider_destroy(p);
    /* Simulate a phone distance refresh while the first road query is in
     * flight. Its exact GPS fix still identifies the same current road. */
    p = cr_stock_psf_provider_create();
    assert(p);
    other = snapshot();
    other.flags = CR_NAV_ACTIVE;
    other.maneuver = (maneuver_state_t){.icon = ICON_TURN};
    other.distance_ms -= CP_NAV_FRESH_MS + 1;
    pthread_mutex_lock(&query_mutex);
    pause_query = 1;
    query_entered = 0;
    pthread_mutex_unlock(&query_mutex);
    submit_latest(p, &other);
    uint64_t began = now_ms();
    for (;;) {
        pthread_mutex_lock(&query_mutex);
        int entered = query_entered;
        pthread_mutex_unlock(&query_mutex);
        if (entered) {
            break;
        }
        assert(now_ms() - began < 1000);
        struct timespec pause = {0, 1000000};
        nanosleep(&pause, NULL);
    }
    refreshed = other;
    refreshed.distance_ms = now_ms();
    submit_latest(p, &refreshed);
    pthread_mutex_lock(&query_mutex);
    pause_query = 0;
    pthread_cond_signal(&query_ready);
    pthread_mutex_unlock(&query_mutex);
    wait_completed(p);
    assert(strstr(road_log, "stage=complete seq=1") && strstr(road_log, "result=verified"));
    assert(cr_stock_psf_provider_road(p, &refreshed, now_ms(), &style) && style.road_class == 1);
    assert(!cr_stock_psf_provider_get(p, &refreshed, now_ms(), &out));
    cr_stock_psf_provider_destroy(p);
    fixture = "";
    p = cr_stock_psf_provider_create();
    assert(p);
    s = snapshot();
    submit_latest(p, &s);
    wait_completed(p);
    assert(!cr_stock_psf_provider_get(p, &s, now_ms(), &out) && !out.key);
    cr_stock_psf_provider_destroy(p);
    return 0;
}
