#include "../src/carplay_video_decoder/metrics.h"
#include "../src/carplay_video_decoder/cadence.h"
#include "../src/carplay_video_decoder/overlay.h"
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
int main(int argc, char **argv) {
    assert(vp_cadence_due(0, 0, 0)); /* first successful swap publishes immediately */
    assert(!vp_cadence_due(0.249, 0, 1));
    assert(vp_cadence_due(0.25, 0, 1));
    assert(vp_cadence_due(0.1, 1, 1)); /* clock regression */
    unsigned publications = 0;
    double last = 0;
    for (unsigned frame = 0; frame <= 120; ++frame) {
        double at = frame / 120.0;
        if (vp_cadence_due(at, last, publications != 0)) {
            ++publications;
            last = at;
        }
    }
    assert(publications == 5);            /* 120 fps does not cause 120 filesystem writes */
    assert(vp_cadence_due(1.3, last, 1)); /* idle refresh renews lease */
    VPMetrics m;
    vp_metrics_init(&m, 10, 0);
    assert(m.fps < 0 && m.decode_ms < 0 && m.heap_bytes < 0);
    vp_metrics_submit(&m, 100, 10.01);
    vp_metrics_submit(&m, 200, 10.02);
    vp_metrics_output(&m, 200, 10.03);
    assert(fabs(m.decode_ms - 10) < 0.001);
    vp_metrics_output(&m, 100, 10.05);
    assert(fabs(m.decode_ms - 40) < 0.001);
    vp_metrics_output(&m, 100, 10.06);
    assert(m.decode_ms < 0); /* duplicate */
    vp_metrics_output(&m, 999, 10.06);
    assert(m.decode_ms < 0); /* decoder changed PTS */
    for (unsigned i = 0; i < 30; ++i)
        vp_metrics_present(&m, 10.1 + i / 30.0, 4);
    assert(!vp_metrics_update(&m, 10.5, CLOCKS_PER_SEC / 4, 100));
    assert(vp_metrics_update(&m, 11, CLOCKS_PER_SEC / 2, 1048576));
    assert(m.fps == 30 && m.cpu_pct == 50 && m.heap_bytes == 1048576);
    /* Keepalive swaps never call present: FPS must fall to zero. */
    assert(vp_metrics_update(&m, 12, CLOCKS_PER_SEC, -1));
    assert(m.fps == 0 && m.heap_bytes < 0);
    assert(vp_metrics_update(&m, 13, (clock_t)-1, -1));
    assert(m.cpu_pct < 0);
    vp_metrics_submit(&m, 123, 13);
    vp_metrics_output(&m, 123, 12);
    assert(m.decode_ms < 0);
    for (unsigned i = 0; i < VP_TIMINGS + 1; ++i)
        vp_metrics_submit(&m, i, 14);
    vp_metrics_output(&m, 0, 14.1);
    assert(m.decode_ms < 0); /* overwritten sample */
    vp_metrics_output(&m, VP_TIMINGS, 14.1);
    assert(fabs(m.decode_ms - 100) < 0.001);
    /* Uneven display cadence and output drops must remain visible even when
     * the average input/output rate looks healthy. Idle time is not a frame. */
    VPMetrics cadence;
    vp_metrics_init(&cadence, 20, 0);
    for (unsigned i = 0; i < 30; ++i) {
        vp_metrics_submit(&cadence, i, 20 + i / 30.0);
        vp_metrics_output(&cadence, i, 20 + i / 30.0 + 0.01);
    }
    vp_metrics_present(&cadence, 20.1, 4);
    vp_metrics_present(&cadence, 20.14, 4);
    vp_metrics_present(&cadence, 20.34, 4);
    cadence.dropped = 27;
    assert(vp_metrics_update(&cadence, 21, 0, 0));
    assert(cadence.input_fps == 30 && cadence.output_fps == 30 && cadence.fps == 3);
    assert(cadence.dropped_interval == 27 && fabs(cadence.gap_max_ms - 200) < 0.001);
    assert(vp_metrics_update(&cadence, 22, 0, 0));
    assert(cadence.input_fps == 0 && cadence.output_fps == 0 && cadence.fps == 0);
    assert(cadence.dropped_interval == 0 && cadence.gap_max_ms == 0);
    vp_metrics_present(&cadence, 22.5, 4);
    assert(vp_metrics_update(&cadence, 23, 0, 0));
    assert(fabs(cadence.gap_max_ms - 2160) < 0.001); /* includes idle until resume */
    VPMetrics peaks;
    vp_metrics_init(&peaks, 30, 0);
    vp_metrics_peak(&peaks, VP_SWAP, 200);
    vp_metrics_peak(&peaks, VP_SWAP, 2);
    vp_metrics_source(&peaks, 30.1);
    vp_metrics_source(&peaks, 30.35);
    assert(!vp_metrics_update(&peaks, 30.9, 0, 0));
    assert(vp_metrics_update(&peaks, 31, 0, 0));
    assert(peaks.peaks[VP_SWAP] == 200 && fabs(peaks.peaks[VP_SOURCE_GAP] - 250) < 0.001);
    assert(vp_metrics_update(&peaks, 32, 0, 0));
    assert(peaks.peaks[VP_SWAP] == 0 && peaks.peaks[VP_SOURCE_GAP] == 0);
    vp_metrics_source(&peaks, 32.1);
    assert(vp_metrics_update(&peaks, 33, 0, 0));
    assert(fabs(peaks.peaks[VP_SOURCE_GAP] - 1750) < 0.001);
    uint8_t *pixels = malloc(VP_HUD_W * VP_HUD_H * 3);
    assert(pixels);
    probe_geometry g = {{0, 0, 1440, 455}, {360, 85, 720, 280}, 1, 1};
    m.fps = 29.8;
    m.decode_ms = 8.4;
    m.draw_ms = 4.7;
    m.cpu_pct = 42.0;
    m.heap_bytes = 25165824;
    m.omx_bytes = 16 * 1048576;
    m.last_frame = 19.98;
    vp_overlay_pixels(pixels, &m, 20, 0, &g);
    vp_service_pixels(pixels, &m, 20, 0, &g);
    if (argc == 2) {
        FILE *f = fopen(argv[1], "wb");
        assert(f);
        fprintf(f, "P6\n%d %d\n255\n", VP_HUD_W, VP_HUD_H);
        assert(fwrite(pixels, 3, VP_HUD_W * VP_HUD_H, f) == VP_HUD_W * VP_HUD_H);
        fclose(f);
    }
    vp_overlay_pixels(pixels, &m, 20, -1, &g);
    m.fps = m.decode_ms = m.draw_ms = m.cpu_pct = -1;
    m.heap_bytes = -1;
    m.last_frame = 0;
    vp_overlay_pixels(pixels, &m, 20, 1, &g);
    vp_service_pixels(pixels, &m, 20, 1, &g);
    free(pixels);
    puts("Metrics: timestamp matching/reorder/expiry, CPU intervals, zero FPS without new frames, "
         "unknown values, HUD bounds passed");
}
