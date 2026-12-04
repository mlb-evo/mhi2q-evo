#ifndef WIRELESS_SCREEN_GEOMETRY_H
#define WIRELESS_SCREEN_GEOMETRY_H
#include <stddef.h>
struct wsg_geometry {
    unsigned width, height, coded_width, coded_height, profile, level, sps_id;
};
/* Bounded SPS prefix reader for progressive 8-bit 4:2:0 baseline/main/high.
 * Rejects custom scaling matrices. Extracts geometry through cropping; does
 * not validate VUI/HRD, all RBSP trailing bits, PPS or slice semantics. */
int wsg_sps(const unsigned char *, size_t, struct wsg_geometry *);
/* One SPS/one PPS supported for this diagnostic gate; raw avcC or avcC box.
 * Structural config validation must also pass wsr_avcc. */
int wsg_config(const unsigned char *, size_t, unsigned width, unsigned height);
#endif
