#include "log.h"
#include "metrics.h"
#include <string.h>
#include <stdio.h>
#ifdef __QNX__
#include <malloc.h>
#endif
void vp_metrics_peak(VPMetrics *m, unsigned stage, double ms) {
    if (stage < VP_STAGE_COUNT && ms > m->window_peaks[stage])
        m->window_peaks[stage] = ms;
}
static double metrics_now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return -1;
    return t.tv_sec + t.tv_nsec / 1e9;
}
void vp_metrics_poll(VPMetrics *m, double start, double end, unsigned timeout_ms) {
    double elapsed = (end - start) * 1000;
    vp_metrics_peak(m, VP_POLL, elapsed);
    vp_metrics_peak(m, VP_POLL_OVERRUN, elapsed - timeout_ms);
}
void vp_metrics_source(VPMetrics *m, double at) {
    if (m->source_seen)
        vp_metrics_peak(m, VP_SOURCE_GAP, (at - m->last_source) * 1000);
    m->last_source = at;
    m->source_seen = 1;
}
void vp_metrics_init(VPMetrics *m, double now, clock_t cpu) {
    memset(m, 0, sizeof(*m));
    m->window = now;
    m->log_at = now;
    m->cpu_start = cpu;
    m->fps = m->cpu_pct = m->decode_ms = m->draw_ms = -1;
    m->heap_bytes = -1;
    m->unpack_ms = m->upload_ms = m->render_ms = m->swap_ms = -1;
}
void vp_metrics_submit(VPMetrics *m, int64_t pts, double at) {
    ++m->submitted;
    unsigned i = m->next++ % VP_TIMINGS;
    m->input[i].valid = 1;
    m->input[i].pts = pts;
    m->input[i].at = at;
}
void vp_metrics_output(VPMetrics *m, int64_t pts, double at) {
    ++m->outputs;
    m->decode_ms = -1;
    for (unsigned i = 0; i < VP_TIMINGS; ++i)
        if (m->input[i].valid && m->input[i].pts == pts) {
            if (at >= m->input[i].at)
                m->decode_ms = (at - m->input[i].at) * 1000;
            vp_metrics_peak(m, VP_DECODE, m->decode_ms);
            m->input[i].valid = 0;
            break;
        }
}
void vp_metrics_present(VPMetrics *m, double at, double draw_ms) {
    if (m->presented && at >= m->last_frame) {
        double gap = (at - m->last_frame) * 1000;
        if (gap > m->window_gap_max_ms)
            m->window_gap_max_ms = gap;
    }
    vp_metrics_peak(m, VP_DRAW, draw_ms);
    ++m->presented;
    m->last_frame = at;
    m->draw_ms = draw_ms;
}
int vp_metrics_update(VPMetrics *m, double now, clock_t cpu, int64_t heap) {
    double elapsed = now - m->window;
    if (elapsed < 1)
        return 0;
    m->fps = (double)(m->presented - m->window_frames) / elapsed;
    m->cpu_pct = cpu != (clock_t)-1 && m->cpu_start != (clock_t)-1 && cpu >= m->cpu_start
                     ? 100.0 * (double)(cpu - m->cpu_start) / CLOCKS_PER_SEC / elapsed
                     : -1;
    m->input_fps = (double)(m->submitted - m->window_submitted) / elapsed;
    m->output_fps = (double)(m->outputs - m->window_outputs) / elapsed;
    m->dropped_interval = m->dropped - m->window_dropped;
    m->window_dropped = m->dropped;
    m->gap_max_ms = m->window_gap_max_ms;
    m->window_gap_max_ms = 0;
    memcpy(m->peaks, m->window_peaks, sizeof(m->peaks));
    memset(m->window_peaks, 0, sizeof(m->window_peaks));
    m->heap_bytes = heap;
    m->window = now;
    m->window_frames = m->presented;
    m->cpu_start = cpu;
    m->window_submitted = m->submitted;
    m->window_outputs = m->outputs;
    return 1;
}
void vp_metrics_sample(VPMetrics *m, double now) {
    if (now - m->window < 1)
        return;
    double sample_start = metrics_now();
    int64_t heap = -1;
#ifdef __QNX__
    /* QNX reports small and big allocated blocks separately; not RSS/GPU memory. */
    struct mallinfo info = mallinfo();
    if (info.usmblks >= 0 && info.uordblks >= 0)
        heap = (int64_t)info.usmblks + info.uordblks;
#endif
    if (vp_metrics_update(m, now, clock(), heap)) {
        for (unsigned i = 0; i < VP_STAGE_COUNT; ++i) {
            if (m->peaks[i] > m->log_peaks[i])
                m->log_peaks[i] = m->peaks[i];
        }
        if (m->gap_max_ms > m->log_gap_max_ms)
            m->log_gap_max_ms = m->gap_max_ms;
        m->log_dropped += m->dropped_interval;
        if (now - m->log_at < VP_METRICS_LOG_SECONDS)
            return;
        static const char *names[VP_STAGE_COUNT] = {
            "read",         "submit",  "refill", "unpack",   "upload",       "render",
            "swap",         "surface", "lease",  "draw",     "ready-wait",   "source-gap",
            "callback-gap", "decode",  "work",   "poll",     "poll-overrun", "wake-lag",
            "log",          "sample",  "cycle",  "drop-age", "show-age",     "gpu-finish"};
        char line[2048];
        int used = snprintf(line, sizeof(line), "VP peaks interval-end=%.3f", now);
        for (unsigned i = 0; i < VP_STAGE_COUNT && used > 0 && (size_t)used < sizeof(line); ++i) {
            int n = snprintf(line + used, sizeof(line) - (size_t)used, " %s-max-ms=%.2f", names[i],
                             m->log_peaks[i]);
            if (n < 0 || (size_t)n >= sizeof(line) - (size_t)used)
                break;
            used += n;
        }
        if (used < 0 || (size_t)used >= sizeof(line))
            return;
        snprintf(line + used, sizeof(line) - (size_t)used,
                 "\nVP metrics fps-new=%.1f fps-input=%.1f fps-output=%.1f dropped-window=%llu "
                 "present-gap-max-ms=%.2f omx-ms=%.2f draw-prev-ms=%.2f unpack-ms=%.2f "
                 "upload-ms=%.2f render-ms=%.2f swap-ms=%.2f cpu-process-pct=%.1f heap-bytes=%lld "
                 "omx-buffer-bytes=%u e2e=unavailable\n",
                 m->fps, m->input_fps, m->output_fps, (unsigned long long)m->log_dropped,
                 m->log_gap_max_ms, m->decode_ms, m->draw_ms, m->unpack_ms, m->upload_ms, m->render_ms,
                 m->swap_ms, m->cpu_pct, (long long)m->heap_bytes, (unsigned)m->omx_bytes);
        m->log_at = now;
        memset(m->log_peaks, 0, sizeof(m->log_peaks));
        m->log_gap_max_ms = 0;
        m->log_dropped = 0;
        double log_start = metrics_now();
        vp_log("%s", line);
        double finished = metrics_now();
        /* The report cannot include its own completed write. These samples
         * intentionally belong to the next interval, including long stalls. */
        vp_metrics_peak(m, VP_LOG, (finished - log_start) * 1000);
        vp_metrics_peak(m, VP_SAMPLE, (finished - sample_start) * 1000);
    }
}
