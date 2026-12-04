#ifndef WLAN_HMI_BRIDGE_H
#define WLAN_HMI_BRIDGE_H
#include "receiver_internal.h"
#include "../session/engine.h"
int wlan_hmi_info(struct receiver *);
void wlan_hmi_written(struct receiver *);
int wlan_hmi_tick(struct receiver *, uint64_t now_ms);
void wlan_hmi_close(struct receiver *);
/* The event-channel port of the shared scheduler. */
struct cp_event_port wlan_event_port(struct receiver *);
#endif
