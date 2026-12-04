#ifndef VS_RENDERER_CHILD_H
#define VS_RENDERER_CHILD_H
/*
 * Ownership of the always-on cluster maneuver renderer (maneuver_render).
 *
 * The video service already owns the cluster graphics producers (background 99,
 * decoder video 3), so it also launches the maneuver plane (displayable 98). The
 * renderer connects to Java RendererServer on its own and stays transparent while
 * idle. This module only supervises the process: spawn with stdout/stderr to the
 * renderer log, bounded exponential restart, TERM then KILL on shutdown.
 */
#include <sys/types.h>

/* Restart policy (not protocol): first retry, cap, and the run time after which a
 * later exit is treated as a fresh failure series. */
#define VS_RENDERER_RETRY_FIRST_SECONDS 1.0
#define VS_RENDERER_RETRY_MAX_SECONDS 30.0
#define VS_RENDERER_STABLE_SECONDS 30.0
#define VS_RENDERER_TERM_GRACE_SECONDS 2.0
#define VS_RENDERER_NAME "maneuver_render"
#ifndef VS_RENDERER_LOG
#define VS_RENDERER_LOG "/tmp/maneuver_render.log"
#endif

typedef struct {
    pid_t pid;
    double started, retry_at, terminate_at;
    unsigned failures;
    int missing_logged;
} VSRendererChild;

void vs_renderer_init(VSRendererChild *);
/* allowed=0 stops the child (TERM, KILL after the grace); allowed=1 keeps one
 * child running from <directory>/maneuver_render. Never blocks. */
void vs_renderer_tick(VSRendererChild *, const char *directory, int allowed, double now);
int vs_renderer_running(const VSRendererChild *);
#endif
