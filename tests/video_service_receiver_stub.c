/* Controller-only test seam. Receive/crypto/socketpair integration is covered
 * separately by video_service_receive_test.py with the real service sources. */
#include "../src/carplay_video_service/receiver.h"
#include <sys/socket.h>
#include <unistd.h>
#ifdef VS_TEST_RECEIVER_STATE
#include <stdio.h>
static uint64_t receiver_state(int wireless) {
    unsigned long long epoch = 0, wireless_epoch = 0;
    FILE *file = fopen(VS_TEST_RECEIVER_STATE, "r");
    if (file) {
        if (fscanf(file, "%llu %llu", &epoch, &wireless_epoch) != 2)
            epoch = wireless_epoch = 0;
        fclose(file);
    }
    return wireless ? wireless_epoch : epoch;
}
#endif
struct VSReceiver {
    int unused;
};
static VSReceiver receiver;
VSReceiver *vs_receiver_open(void) {
    return &receiver;
}
void vs_receiver_close(VSReceiver *r) {
    (void)r;
}
uint64_t vs_receiver_active_epoch(VSReceiver *r) {
    (void)r;
#ifdef VS_TEST_RECEIVER_STATE
    return receiver_state(0);
#else
    return 1;
#endif
}
uint64_t vs_receiver_presentation_epoch(VSReceiver *r) {
    (void)r;
#ifdef VS_TEST_RECEIVER_STATE
    return receiver_state(1);
#else
    return 0;
#endif
}
int vs_receiver_splash_active(VSReceiver *r) {
    (void)r;
    return 0;
}
int vs_receiver_attach_decoder(VSReceiver *r, uint64_t epoch) {
    int p[2];
    (void)r;
    (void)epoch;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, p))
        return -1;
    close(p[0]);
    return p[1];
}

uint64_t vs_receiver_video_epoch(VSReceiver *r) {
    (void)r;
    return 0;
}

int vs_receiver_zoom(void *r, uint64_t epoch, int steps) {
    (void)r;
    (void)epoch;
    (void)steps;
    return 0;
}
int vs_receiver_main_presenting(VSReceiver *r) {
    (void)r;
    return 0;
}
