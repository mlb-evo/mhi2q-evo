#ifndef CARPLAY_AUDIO_HELPER_H
#define CARPLAY_AUDIO_HELPER_H
#include "../common/wireless_audio/audio_ipc.h"
#include <sys/types.h>
/* One event-loop owner. Initialize to zero with fd=-1. Never copy a live owner.
 * Session/lane generations, heartbeat admission and focus belong to the caller. */
struct wai_helper {
    int fd;
    pid_t pid;
    unsigned stopping;
    uint64_t generation, report_at, heartbeat_at, kill_at;
};
/* A live/stopping child cannot be replaced. A fresh child needs a nonzero,
 * caller-issued generation. Path/argv and WAI fd3 are identical for USB/WLAN. */
int wai_helper_start(struct wai_helper *, const char *path, uint64_t generation, uint64_t now);
/* Revoke IPC immediately, request STOP/TERM once, retain PID until reaped. */
void wai_helper_stop(struct wai_helper *, uint64_t now);
/* Nonblocking wait; escalate after WAI_CLOSE_MS. Return 1 once on reap (including
 * ECHILD), resetting the owner. Caller then retires lanes/cancels native focus. */
int wai_helper_poll(struct wai_helper *, uint64_t now);
#endif
