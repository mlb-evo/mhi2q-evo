#ifndef CARPLAY_VIDEO_CONFIG_H
#define CARPLAY_VIDEO_CONFIG_H
/* Build scripts map CARPLAY_SUPERSAMPLING=1|1.25|2 to integer percentages.
 * 1 works on P5092; 2 was rejected at 2880x910. 1.25 works on HU (2026-09-27); extended testing is
 * pending. */
#ifndef CARPLAY_SS_PERCENT
#define CARPLAY_SS_PERCENT 100
#endif
#if CARPLAY_SS_PERCENT == 100
#define CP_SS_LABEL "1"
#define CP_VIDEO_H 455
#define CP_WIRE_PIXEL(n) (n)
#elif CARPLAY_SS_PERCENT == 125
#define CP_SS_LABEL "1.25"
/* Even coded height; view/safe geometry rounds to nearest even pixel.
 * 570/455 differs from 1.25 by 0.22%; output and physical size stay fixed. */
#define CP_VIDEO_H 570
#define CP_WIRE_PIXEL(n) ((((n)*125 + 100) / 200) * 2)
#elif CARPLAY_SS_PERCENT == 200
#define CP_SS_LABEL "2"
#define CP_VIDEO_H 910
#define CP_WIRE_PIXEL(n) ((n)*2)
#else
#error CARPLAY_SS_PERCENT must be 100, 125 or 200
#endif
#define CP_MAIN_VIDEO_W 1024
#define CP_MAIN_VIDEO_H 480
/* Main MMI profiles have independent geometry; never VC supersampling. */
#ifdef CARPLAY_MAIN_DISPLAY
#if CARPLAY_SS_PERCENT != 100
#error Main MMI does not support VC supersampling
#endif
#undef CP_VIDEO_H
#define CP_VIDEO_H CP_MAIN_VIDEO_H
#define CP_VIDEO_W CP_MAIN_VIDEO_W
#define CP_MAIN_MARKER "wireless-main-display=1024x480-id59-v1"
#else
#define CP_VIDEO_W (1440 * CARPLAY_SS_PERCENT / 100)
#endif
#define CP_CODED_H ((CP_VIDEO_H + 1) & ~1)
#define CP_SS_MARKER "carplay-supersampling=" CP_SS_LABEL
#define CP_CLUSTER_MARKER "wireless-cluster-decode-only=1440x455"
#endif
