#ifndef VP_OVERLAY_H
#define VP_OVERLAY_H
#include "metrics.h"
#include "geometry.h"
#define VP_HUD_W 336
#define VP_HUD_H 241
/* mode -1 means no fresh Java View; safe rectangle is then omitted. */
void vp_overlay_pixels(uint8_t *, const VPMetrics *, double, int, const probe_geometry *);
void vp_service_pixels(uint8_t *, const VPMetrics *, double, int, const probe_geometry *);
#endif
