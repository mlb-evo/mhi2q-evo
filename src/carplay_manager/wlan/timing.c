/* Receiver-owned IPv4 UDP adapter for the shared AirPlay clock. */
#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "receiver_internal.h"
#include "timing.h"
#include <arpa/inet.h>
#include <string.h>
#include <sys/socket.h>

int wlan_timing_init(struct receiver *r) {
    r->timing_request_at = r->timing_peer_port = 0;
    return airplay_clock_init(&r->feedback_clock);
}
void wlan_timing_request(struct receiver *r) {
    struct airplay_clock *clock = &r->feedback_clock;
    struct sockaddr_in peer;
    unsigned char p[AP_TIME_TIMING_BYTES];
    uint64_t ms = airplay_clock_now_ms();
    if (r->timing_fd < 0 || !clock->initialized || !r->timing_peer_port ||
        ms < r->timing_request_at ||
        !airplay_clock_timing_request(clock, p, airplay_clock_now_ns())) {
        return;
    }
    memset(&peer, 0, sizeof(peer));
    peer.sin_family = AF_INET;
    peer.sin_addr = r->peer_address;
    peer.sin_port = htons((uint16_t)r->timing_peer_port);
    clock->pending_valid =
        sendto(r->timing_fd, p, sizeof(p), 0, (struct sockaddr *)&peer, sizeof(peer)) == sizeof(p);
    r->timing_request_at = ms + WIRELESS_TIMING_REQUEST_INTERVAL_MS;
}
void wlan_timing_receive(struct receiver *r) {
    unsigned char p[AP_TIME_TIMING_BYTES + 1];
    struct sockaddr_in a;
    socklen_t len = sizeof(a);
    ssize_t n = recvfrom(r->timing_fd, p, sizeof(p), 0, (struct sockaddr *)&a, &len);
    struct airplay_clock *clock = &r->feedback_clock;
    unsigned type = n > 0 ? airplay_clock_timing_type(p, (size_t)n) : 0;
    if (!type || len != sizeof(a) || a.sin_family != AF_INET ||
        a.sin_addr.s_addr != r->peer_address.s_addr || !a.sin_port ||
        (r->timing_peer_port && a.sin_port != htons((uint16_t)r->timing_peer_port)) ||
        !clock->initialized) {
        return;
    }
    if (type == AP_TIME_TIMING_REQUEST) {
        if (airplay_clock_timing_reply(clock, p, airplay_clock_now_ns())) {
            (void)sendto(r->timing_fd, p, AP_TIME_TIMING_BYTES, 0, (struct sockaddr *)&a, len);
        }
    } else if (r->timing_peer_port) {
        airplay_clock_adjust(clock, p, airplay_clock_now_ns());
    }
}
