#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/usb/iap2_application.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
#include "../src/carplay_manager/vehicle_provider.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static uint64_t epoch;
static unsigned updates;
static uint64_t now_ms(void) {
    struct timespec t;
    assert(!clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u;
}
int dsicarplay_vehicle_snapshot(struct dsicarplay_provider *d, struct cm_vehicle_measurements *m,
                                struct cm_vehicle_identity *identity) {
    assert(d);
    if (identity) {
        identity->engine_valid = 1;
        identity->engine = 1;
    }
    if (m) {
        memset(m, 0, sizeof(*m));
        m->generation = 1;
        m->status.valid = IAP2_VEHICLE_ALL;
        m->status.range_warning = 1;
        m->status.range_km = 450;
        m->status.temperature_deci_c = -6;
        m->speed_valid = 1;
        m->speed_mm_s = 10000;
        m->speed_observed_ms = now_ms();
        const char gga[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
        memcpy(m->gga.sentence, gga, sizeof(gga));
        m->gga.size = sizeof(gga) - 1;
        m->gga.observed_ms = now_ms();
        m->gga.revision = 1;
    }
    return 1;
}
void dsicarplay_vehicle_warning_lease(struct dsicarplay_provider *d, uint64_t epoch,
                                      unsigned fields, uint64_t now) {
    (void)d;
    (void)epoch;
    (void)fields;
    (void)now;
}
uint64_t dsicarplay_phone_begin(struct dsicarplay_provider *d) {
    assert(d);
    epoch = 91;
    return epoch;
}
void dsicarplay_phone_end(struct dsicarplay_provider *d) {
    assert(d);
    epoch = 0;
    cp_log_puts("fixture=epoch_closed");
}
int dsicarplay_now_playing_update(struct dsicarplay_provider *d, uint64_t at,
                                  const struct iap2_now_playing_state *s) {
    assert(d && epoch && at == epoch);
    assert(!strcmp(s->track.title, "USB Track") && !strcmp(s->track.artist, "USB Artist"));
    ++updates;
    cp_log_printf("fixture=now_playing updates=%u status=%u\n", updates, s->playback.status);
    return 1;
}
int dsicarplay_coverart_update(struct dsicarplay_provider *d, uint64_t at, const char *path,
                               uint32_t id) {
    assert(d);
    if (!path) {
        return 1;
    }
    assert(epoch && at == epoch && id);
    FILE *f = fopen(path, "rb");
    unsigned char header[24];
    assert(f && fread(header, 1, sizeof(header), f) == sizeof(header));
    assert(!memcmp(header, "\x89PNG\r\n\x1a\n", 8));
    assert(header[16] == 0 && header[17] == 0 && header[18] == 1 && header[19] == 0);
    assert(header[20] == 0 && header[21] == 0 && header[22] == 1 && header[23] == 0);
    fclose(f);
    cp_log_puts("fixture=coverart_published");
    return 1;
}
int dsicarplay_phone_update(struct dsicarplay_provider *d, uint64_t at,
                            const struct iap2_phone_state *state, enum iap2_phone_family family) {
    assert(d && epoch && at == epoch && family < IAP2_PHONE_FAMILY_COUNT);
    assert(state->revisions[family]);
    cp_log_printf("fixture=phone family=%u\n", (unsigned)family);
    return 1;
}
int main(int argc, char **argv) {
    assert(argc == 2 && !cp_log_start(STDERR_FILENO, "wired-iap2-fixture"));
    struct cm_usb_iap2_application *a = calloc(1, sizeof(*a));
    assert(a && cm_usb_iap2_application_start(a, atoi(argv[1]), (void *)1, now_ms()));
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    assert(flags >= 0 && fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) >= 0);
    uint64_t deadline = now_ms() + 15000;
    unsigned stopped = 0;
    while (now_ms() < deadline) {
        uint64_t now = now_ms();
        if (!cm_usb_iap2_application_tick(a, now)) {
            break;
        }
        char command;
        if (read(STDIN_FILENO, &command, 1) == 1) {
            if (command == 'E') {
                stopped = 1;
                break;
            }
        }
        struct pollfd empty = {-1, 0, 0};
        poll(&empty, 0, 2);
    }
    cm_usb_iap2_application_stop(a);
    assert(!epoch);
    free(a);
    cp_log_stop();
    return stopped ? 0 : 1;
}
