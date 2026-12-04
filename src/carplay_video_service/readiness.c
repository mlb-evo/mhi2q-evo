/* Bounded IPC readiness probe. Never starts or stops a service or video stream. */
#define _POSIX_C_SOURCE 200809L
#include "../common/async_log.h"
#include "readiness.h"
#include "../common/carplay_video/receiver_ipc.h"
#include <signal.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#ifndef VS_READY_TIMEOUT_MS
#define VS_READY_TIMEOUT_MS 15000
#endif
#define VS_TICK_MS 200
static volatile sig_atomic_t stopped;
static void on_stop(int sig) {
    (void)sig;
    stopped = 1;
}
static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void tick(void) {
    struct timespec t = {0, VS_TICK_MS * 1000000L};
    nanosleep(&t, NULL);
}
static int allowed(const char *flag) {
    return !stopped && access(flag, F_OK) == 0 && access(VS_STOP_FILE, F_OK) != 0;
}
int vs_wait_ready(const char *directory, int main_lane) {
    char flag[512], decoder[512];
    snprintf(flag, sizeof(flag), "%s/carplay_video_auto.enabled", directory);
    snprintf(decoder, sizeof(decoder), "%s/carplay_video_decoder", directory);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_stop);
    signal(SIGINT, on_stop);
    signal(SIGHUP, on_stop);
    if (!allowed(flag)) {
        cp_log_printf("video readiness: disabled or explicitly stopped\n");
        return 1;
    }
    if (access(decoder, X_OK)) {
        perror("video readiness service/decoder dependency");
        return 1;
    }
    if (main_lane) {
        snprintf(decoder, sizeof(decoder), "%s/wireless_video_decoder", directory);
        if (access(decoder, X_OK)) {
            perror("video readiness main decoder dependency");
            return 1;
        }
    }
    long long end = now_ms() + VS_READY_TIMEOUT_MS;
    while (allowed(flag) && now_ms() < end) {
        if (cv_client_ready(0) && (!main_lane || (cv_client_ready(1) && cv_client_splash_ready())))
            return 0;
        tick();
    }
    cp_log_printf("video readiness: readiness timeout or disabled service\n");
    return 1;
}
