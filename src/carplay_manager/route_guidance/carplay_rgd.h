#ifndef CM_CARPLAY_RGD_H
#define CM_CARPLAY_RGD_H
/*
 * CarPlay route guidance owner for one transport (USB application or WLAN
 * receiver). Lifetime follows the owner; begin/reset bracket each phone
 * session. Java RouteGuidance turns the published state into stock cluster
 * BAP (LSG 0x32) RGI and forwards owned navigation evidence to the native
 * maneuver renderer. Position never replaces the phone maneuver.
 */
#include <stddef.h>
#include <stdint.h>
#include "../../common/carplay_nav.h"

struct carplay_rgd;
/* type: CPHB_EVT_RGD_UPDATE (sticky text), CPHB_EVT_GUIDANCE_SCENE (sticky
 * binary scene) or CPHB_EVT_GUIDANCE_ALIVE (non-sticky binary liveness). */
typedef void (*carplay_rgd_publish_fn)(void *, unsigned type, const void *, size_t);
struct carplay_rgd *carplay_rgd_start(carplay_rgd_publish_fn, void *context);
void carplay_rgd_stop(struct carplay_rgd *);
/* Start of a phone session: clear stale guidance. */
void carplay_rgd_begin(struct carplay_rgd *);
/* End of a session: publish a hard clear. The caller owns delivery/flush. */
void carplay_rgd_reset(struct carplay_rgd *, const char *reason);
/* Whole control CSM. */
void carplay_rgd_receive(struct carplay_rgd *, unsigned id, const unsigned char *message, size_t n,
                         uint64_t now_ms);
void carplay_rgd_tick(struct carplay_rgd *, uint64_t now_ms, const struct cp_nav_fix *);
#endif
