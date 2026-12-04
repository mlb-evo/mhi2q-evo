#include "../src/carplay_video_decoder/log.h"
#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <assert.h>
#include <string.h>
#include <math.h>
static long long fake_ns = 11000000000LL;
static unsigned writes;
static char report[4096];
static int fake_clock_gettime(clockid_t id, struct timespec *t) {
    assert(id == CLOCK_MONOTONIC);
    t->tv_sec = fake_ns / 1000000000LL;
    t->tv_nsec = fake_ns % 1000000000LL;
    return 0;
}
static int slow_log(const char *format, ...) {
    ++writes;
    va_list args;
    va_start(args, format);
    int n = vsnprintf(report, sizeof(report), format, args);
    va_end(args);
    assert(n > 0 && (size_t)n < sizeof(report));
    fake_ns += 200000000LL;
    return n;
}
#define clock_gettime fake_clock_gettime
#define vp_log slow_log
#include "../src/carplay_video_decoder/metrics.c"
#undef clock_gettime
#undef vp_log
int main(void) {
    VPMetrics m;
    vp_metrics_init(&m, 10, 0);
    /* The 1 s window still updates; the line is written per log interval and
     * reports the maximum over every window in it. */
    vp_metrics_peak(&m, VP_DRAW, 9);
    vp_metrics_sample(&m, 11);
    assert(writes == 0 && fabs(m.peaks[VP_DRAW] - 9) < 0.001);
    fake_ns = 40000000000LL;
    vp_metrics_sample(&m, 10 + VP_METRICS_LOG_SECONDS);
    assert(writes == 1 && strstr(report, "log-max-ms=0.00"));
    assert(strstr(report, "draw-max-ms=9.00"));
    assert(strstr(report, "\nVP metrics ") && strstr(report, "e2e=unavailable\n"));
    assert(fabs(m.window_peaks[VP_LOG] - 200) < 0.001);
    assert(fabs(m.window_peaks[VP_SAMPLE] - 200) < 0.001);
    fake_ns = 70000000000LL;
    vp_metrics_sample(&m, 10 + 2 * VP_METRICS_LOG_SECONDS);
    assert(writes == 2 && strstr(report, "log-max-ms=200.00"));
    assert(strstr(report, "draw-max-ms=0.00"));
    assert(strstr(report, "sample-max-ms=200.00"));
    assert(fabs(m.window_peaks[VP_LOG] - 200) < 0.001);
    vp_metrics_init(&m, 40, 0);
    vp_metrics_poll(&m, 40, 40.007, 50);
    assert(fabs(m.window_peaks[VP_POLL] - 7) < 0.001);
    assert(m.window_peaks[VP_POLL_OVERRUN] == 0);
    vp_metrics_poll(&m, 40.1, 40.6, 50);
    assert(vp_metrics_update(&m, 41, 0, 0));
    assert(fabs(m.peaks[VP_POLL] - 500) < 0.001);
    assert(fabs(m.peaks[VP_POLL_OVERRUN] - 450) < 0.001);
    assert(vp_metrics_update(&m, 42, 0, 0));
    assert(m.peaks[VP_POLL] == 0 && m.peaks[VP_POLL_OVERRUN] == 0);
    puts("Metrics log: single write, delayed sink, next-interval reporting and poll overrun/reset "
         "passed");
}
