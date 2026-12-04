/* Maneuver renderer supervision owned by carplay_video_service. */
#include "../src/carplay_video_service/renderer_child.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static void script(const char *dir, const char *body) {
    char path[512];
    snprintf(path, sizeof(path), "%s/" VS_RENDERER_NAME, dir);
    FILE *f = fopen(path, "w");
    assert(f);
    fprintf(f, "#!/bin/sh\n%s\n", body);
    fclose(f);
    assert(!chmod(path, 0755));
}

static void settle(VSRendererChild *r, const char *dir, int allowed, double *now, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        usleep(20000);
        *now += 0.02;
        vs_renderer_tick(r, dir, allowed, *now);
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const char *dir = argv[1];
    VSRendererChild r;
    double now = 100;
    assert(!cp_log_start(STDERR_FILENO, "renderer-child-test"));
    vs_renderer_init(&r);

    /* Missing executable: logged once, retried only after the cap. */
    vs_renderer_tick(&r, dir, 1, now);
    assert(!vs_renderer_running(&r) && r.missing_logged &&
           r.retry_at == now + VS_RENDERER_RETRY_MAX_SECONDS);

    /* A crashing renderer is restarted with growing delays. */
    script(dir, "exit 3");
    r.retry_at = 0;
    vs_renderer_tick(&r, dir, 1, now);
    assert(vs_renderer_running(&r));
    settle(&r, dir, 1, &now, 25);
    assert(!vs_renderer_running(&r) && r.failures == 1 && r.retry_at > now - 1 &&
           r.retry_at <= now + VS_RENDERER_RETRY_FIRST_SECONDS);
    now = r.retry_at;
    vs_renderer_tick(&r, dir, 1, now);
    assert(vs_renderer_running(&r));
    settle(&r, dir, 1, &now, 25);
    assert(r.failures == 2 && r.retry_at > now + VS_RENDERER_RETRY_FIRST_SECONDS);

    /* A healthy renderer stays up; shutdown sends TERM and reaps it. */
    script(dir, "trap 'exit 0' TERM; while :; do sleep 1; done");
    now = r.retry_at;
    vs_renderer_tick(&r, dir, 1, now);
    pid_t pid = r.pid;
    assert(pid > 0);
    settle(&r, dir, 1, &now, 10);
    assert(r.pid == pid);
    vs_renderer_tick(&r, dir, 0, now);
    assert(r.terminate_at > 0);
    for (int i = 0; i < 200 && vs_renderer_running(&r); ++i) {
        settle(&r, dir, 0, &now, 1);
    }
    assert(!vs_renderer_running(&r) && kill(pid, 0) != 0);
    /* Not restarted while disallowed. */
    settle(&r, dir, 0, &now, 5);
    assert(!vs_renderer_running(&r));

    /* A renderer ignoring TERM is killed after the grace period. */
    script(dir, "trap '' TERM; while :; do sleep 1; done");
    r.retry_at = 0;
    vs_renderer_tick(&r, dir, 1, now);
    pid = r.pid;
    assert(pid > 0);
    settle(&r, dir, 1, &now, 5);
    vs_renderer_tick(&r, dir, 0, now);
    now += VS_RENDERER_TERM_GRACE_SECONDS;
    for (int i = 0; i < 200 && vs_renderer_running(&r); ++i) {
        settle(&r, dir, 0, &now, 1);
    }
    assert(!vs_renderer_running(&r));
    cp_log_stop();
    puts("Video service renderer child: missing binary, restart backoff, TERM and KILL passed");
    return 0;
}
