#ifndef CARPLAY_NATIVE_SESSION_H
#define CARPLAY_NATIVE_SESSION_H
#include "dsicarplay/dsicarplay_port.h"
#include "profile/hmi_platform.h"
#include <stdint.h>
/* One native (DSI) session for USB and WLAN (user-approved, 2026-11-10): the
 * provider port, the HMI platform and audio focus over it, readiness
 * publication and the start lifecycle. The object must not move once
 * initialized (the ports point into it).
 *
 * - Phone modes and text-input state are kept and replayed to DSI when the
 *   session becomes ready (the former USB rule); text input is forgotten when
 *   a ready session withdraws.
 * - The start timer begins with the first valid HMI configuration; there is
 *   no limit while waiting for one (the former WLAN rule). */
struct cm_native_session {
    struct dsicarplay_provider *provider;
    struct cm_dsi_port dsi;
    struct cp_hmi_platform hmi;
    struct cp_audio_focus focus;
    /* Transport admission of new native requests (NULL: always). */
    int (*admit)(void *);
    void *context;
    uint64_t generation, start_deadline;
    unsigned configured, ready, started;
    struct dm_state modes;
    int text_input;
    unsigned have_modes, have_text_input;
};
/* open gates focus and media ownership (dsicarplay_port.h); admit gates take. */
void cm_native_session_init(struct cm_native_session *, struct dsicarplay_provider *,
                            int (*open)(void *), int (*admit)(void *), void *context);
void cm_native_session_begin(struct cm_native_session *, uint64_t generation);
/* Withdraws readiness and ends the attempt. */
void cm_native_session_end(struct cm_native_session *);
enum cm_native_start {
    CM_NATIVE_WAITING,
    /* The first valid configuration: the start timer runs. */
    CM_NATIVE_CONFIGURED,
    /* A configuration while configured (a newer generation may apply). */
    CM_NATIVE_UPDATED,
    /* Start failure or abort; *error says why. */
    CM_NATIVE_FAILED
};
/* valid checks the first configuration (an invalid one aborts with
 * WD_ERR_CONFIGURATION); the start timer aborts with WD_ERR_START_TIMEOUT. */
enum cm_native_start
cm_native_session_tick(struct cm_native_session *, uint64_t now,
                       int (*valid)(void *, const struct dm_configuration *, uint64_t generation),
                       void *, struct dm_configuration *, uint64_t *generation, enum wd_error *);
/* Publishes readiness; a rising edge replays the kept modes and text input. */
void cm_native_session_publish(struct cm_native_session *, int ready);
void cm_native_session_started(struct cm_native_session *);
#endif
