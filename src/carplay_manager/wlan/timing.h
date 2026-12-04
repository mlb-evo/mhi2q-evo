#ifndef WLAN_TIMING_H
#define WLAN_TIMING_H
#include "../airplay/clock.h"
/* Receiver polling policy; not an AirPlay wire limit. */
#define WIRELESS_TIMING_REQUEST_INTERVAL_MS AP_CLOCK_REQUEST_INTERVAL_MS
struct receiver;
int wlan_timing_init(struct receiver *);
void wlan_timing_request(struct receiver *);
void wlan_timing_receive(struct receiver *);
#endif
