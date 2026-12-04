#include "overlay.h"
#include "../common/carplay_video_config.h"
#include <stdio.h>
#include <string.h>
#ifndef VP_BUILD_VERSION
#define VP_BUILD_VERSION "DEV"
#endif
/* Local 5x7 uppercase bitmap font, two pixels per cell; no font dependencies. */
static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.,:/%()-_";
static const uint8_t font[][7] = {
    {14, 17, 19, 21, 25, 17, 14}, {4, 12, 4, 4, 4, 4, 14},      {14, 17, 1, 2, 4, 8, 31},
    {30, 1, 1, 14, 1, 1, 30},     {2, 6, 10, 18, 31, 2, 2},     {31, 16, 16, 30, 1, 1, 30},
    {14, 16, 16, 30, 17, 17, 14}, {31, 1, 2, 4, 8, 8, 8},       {14, 17, 17, 14, 17, 17, 14},
    {14, 17, 17, 15, 1, 1, 14},   {14, 17, 17, 31, 17, 17, 17}, {30, 17, 17, 30, 17, 17, 30},
    {14, 17, 16, 16, 16, 17, 14}, {30, 17, 17, 17, 17, 17, 30}, {31, 16, 16, 30, 16, 16, 31},
    {31, 16, 16, 30, 16, 16, 16}, {14, 17, 16, 23, 17, 17, 15}, {17, 17, 17, 31, 17, 17, 17},
    {14, 4, 4, 4, 4, 4, 14},      {7, 2, 2, 2, 18, 18, 12},     {17, 18, 20, 24, 20, 18, 17},
    {16, 16, 16, 16, 16, 16, 31}, {17, 27, 21, 21, 17, 17, 17}, {17, 25, 21, 19, 17, 17, 17},
    {14, 17, 17, 17, 17, 17, 14}, {30, 17, 17, 30, 16, 16, 16}, {14, 17, 17, 17, 21, 18, 13},
    {30, 17, 17, 30, 20, 18, 17}, {15, 16, 16, 14, 1, 1, 30},   {31, 4, 4, 4, 4, 4, 4},
    {17, 17, 17, 17, 17, 17, 14}, {17, 17, 17, 17, 17, 10, 4},  {17, 17, 17, 21, 21, 21, 10},
    {17, 17, 10, 4, 10, 17, 17},  {17, 17, 10, 4, 4, 4, 4},     {31, 1, 2, 4, 8, 16, 31},
    {0, 0, 0, 0, 0, 6, 6},        {0, 0, 0, 0, 4, 4, 8},        {0, 4, 4, 0, 4, 4, 0},
    {1, 2, 2, 4, 8, 8, 16},       {25, 25, 2, 4, 8, 19, 19},    {2, 4, 8, 8, 8, 4, 2},
    {8, 4, 2, 2, 2, 4, 8},        {0, 0, 0, 31, 0, 0, 0},       {0, 0, 0, 0, 0, 0, 31}};
static void text(uint8_t *pixels, int row, const char *s, const uint8_t color[3]) {
    int x = 6, y = 6 + row * 19;
    for (; *s && x + 10 < VP_HUD_W; ++s, x += 12) {
        char ch = (*s >= 'a' && *s <= 'z') ? *s - 'a' + 'A' : *s;
        const char *at = strchr(alphabet, ch);
        if (!at)
            continue;
        const uint8_t *g = font[at - alphabet];
        for (int r = 0; r < 7; ++r)
            for (int c = 0; c < 5; ++c)
                if (g[r] & (16 >> c))
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx)
                            memcpy(pixels + ((y + r * 2 + dy) * VP_HUD_W + x + c * 2 + dx) * 3,
                                   color, 3);
    }
}
static void value(char *out, size_t size, double n, const char *suffix) {
    if (n < 0)
        snprintf(out, size, "N/A");
    else
        snprintf(out, size, "%.1f%s", n, suffix);
}
void vp_overlay_pixels(uint8_t *p, const VPMetrics *m, double now, int mode,
                       const probe_geometry *g) {
    for (unsigned i = 0; i < VP_HUD_W * VP_HUD_H; ++i) {
        p[i * 3] = 12;
        p[i * 3 + 1] = 18;
        p[i * 3 + 2] = 26;
    }
    const uint8_t white[] = {225, 235, 245}, blue[] = {30, 170, 255}, orange[] = {255, 155, 40};
    char a[32], b[32], line[80];
    value(a, sizeof(a), m->fps, "");
    snprintf(line, sizeof(line), "FPS NEW %s", a);
    text(p, 0, line, white);
    value(a, sizeof(a), m->decode_ms, " MS");
    snprintf(line, sizeof(line), "LAT OMX %s", a);
    text(p, 1, line, white);
    value(a, sizeof(a), m->draw_ms, " MS");
    snprintf(line, sizeof(line), "DRAW PREV %s", a);
    text(p, 2, line, white);
    value(a, sizeof(a), m->cpu_pct, "%");
    snprintf(line, sizeof(line), "CPU PROC %s / 1 CORE", a);
    text(p, 3, line, white);
    value(a, sizeof(a), m->heap_bytes < 0 ? -1 : (double)m->heap_bytes / 1048576, " MIB");
    snprintf(line, sizeof(line), "MEM HEAP %s", a);
    text(p, 4, line, white);
    snprintf(line, sizeof(line), "OMX BUFS %.1f MIB", m->omx_bytes / 1048576.0);
    text(p, 5, line, white);
    snprintf(line, sizeof(line), "VIEW %s %dX%d",
             mode < 0 ? "N/A"
             : mode   ? "SMALL"
                      : "FULL",
             g->view.w, g->view.h);
    text(p, 6, line, blue);
    if (mode < 0)
        snprintf(line, sizeof(line), "SAFE N/A - UNCALIBRATED");
    else
        snprintf(line, sizeof(line), "SAFE TEST %d,%d %dX%d", g->safe.x, g->safe.y, g->safe.w,
                 g->safe.h);
    text(p, 7, line, orange);
    value(b, sizeof(b), m->last_frame > 0 ? (now - m->last_frame) * 1000 : -1, "");
    snprintf(line, sizeof(line), "AGE %s MS E2E N/A", b);
    text(p, 8, line, white);
}

/* Fits the provisional 350x250 Small View safe area, including a 6px inset. */
void vp_service_pixels(uint8_t *p, const VPMetrics *m, double now, int mode,
                       const probe_geometry *g) {
    const uint8_t white[] = {225, 235, 245}, blue[] = {30, 170, 255};
    char a[32], b[32], line[80];
    for (unsigned i = 0; i < VP_HUD_W * VP_HUD_H; ++i) {
        p[i * 3] = 12;
        p[i * 3 + 1] = 18;
        p[i * 3 + 2] = 26;
    }
    text(p, 0, "CARPLAY SERVICE", blue);
    text(p, 1, "BUILD " VP_BUILD_VERSION, white);
    text(p, 2, "AUTHOR WAYLAND / SSAA " CP_SS_LABEL "X", white);
    value(a, sizeof(a), m->fps, "");
    snprintf(line, sizeof(line), "FPS NEW %s", a);
    text(p, 3, line, blue);
    value(a, sizeof(a), m->decode_ms, "");
    value(b, sizeof(b), m->draw_ms, "");
    snprintf(line, sizeof(line), "OMX/DRAW %s/%s MS", a, b);
    text(p, 4, line, white);
    value(a, sizeof(a), m->cpu_pct, "%");
    snprintf(line, sizeof(line), "CPU %s / 1 CORE", a);
    text(p, 5, line, white);
    value(a, sizeof(a), m->heap_bytes < 0 ? -1 : (double)m->heap_bytes / 1048576, " MIB");
    snprintf(line, sizeof(line), "HEAP %s", a);
    text(p, 6, line, white);
    snprintf(line, sizeof(line), "OMX BUFFERS %.1f MIB", m->omx_bytes / 1048576.0);
    text(p, 7, line, white);
    snprintf(line, sizeof(line), "DROPS %llu / INTERVAL", (unsigned long long)m->dropped_interval);
    text(p, 8, line, white);
    value(a, sizeof(a), m->last_frame > 0 ? (now - m->last_frame) * 1000 : -1, "");
    snprintf(line, sizeof(line), "FRAME AGE %s MS", a);
    text(p, 9, line, white);
    snprintf(line, sizeof(line), "VIEW %s %dX%d",
             mode < 0 ? "N/A"
             : mode   ? "SMALL"
                      : "FULL",
             g->view.w, g->view.h);
    text(p, 10, line, white);
    text(p, 11, "HOLD OK 2S TO CLOSE", blue);
}
