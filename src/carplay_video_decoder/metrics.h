#ifndef VP_METRICS_H
#define VP_METRICS_H
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#define VP_TIMINGS 256
/* Local diagnostic cadence of the VP peaks/metrics lines; the 1 s metrics
 * window (overlay, fps) is unchanged. Peaks are maxima over the log interval. */
#define VP_METRICS_LOG_SECONDS 30.0
enum {
    VP_READ,
    VP_SUBMIT,
    VP_REFILL,
    VP_UNPACK,
    VP_UPLOAD,
    VP_RENDER,
    VP_SWAP,
    VP_SURFACE,
    VP_LEASE,
    VP_DRAW,
    VP_READY_WAIT,
    VP_SOURCE_GAP,
    VP_CALLBACK_GAP,
    VP_DECODE,
    VP_WORK,
    VP_POLL,
    VP_POLL_OVERRUN,
    VP_WAKE_LAG,
    VP_LOG,
    VP_SAMPLE,
    VP_CYCLE,
    VP_DROP_AGE,
    VP_SHOW_AGE,
    VP_FINISH,
    VP_STAGE_COUNT
};
typedef struct {
    double window, fps, cpu_pct, decode_ms, draw_ms, last_frame;
    double unpack_ms, upload_ms, render_ms, swap_ms;
    clock_t cpu_start;
    uint64_t presented, window_frames;
    uint64_t submitted, outputs, dropped, window_submitted, window_outputs, window_dropped,
        dropped_interval;
    double input_fps, output_fps, gap_max_ms, window_gap_max_ms;
    int64_t heap_bytes;
    size_t omx_bytes;
    struct {
        int valid;
        int64_t pts;
        double at;
    } input[VP_TIMINGS];
    unsigned next;
    double peaks[VP_STAGE_COUNT], window_peaks[VP_STAGE_COUNT], last_source;
    double log_at, log_peaks[VP_STAGE_COUNT], log_gap_max_ms;
    uint64_t log_dropped;
    int source_seen;
} VPMetrics;
void vp_metrics_peak(VPMetrics *, unsigned, double);
void vp_metrics_poll(VPMetrics *, double, double, unsigned);
void vp_metrics_source(VPMetrics *, double);
void vp_metrics_init(VPMetrics *, double, clock_t);
void vp_metrics_submit(VPMetrics *, int64_t, double);
void vp_metrics_output(VPMetrics *, int64_t, double);
void vp_metrics_present(VPMetrics *, double, double);
/* Deterministic interval math separated from platform sampling for tests. */
int vp_metrics_update(VPMetrics *, double, clock_t, int64_t);
void vp_metrics_sample(VPMetrics *, double);
#endif
