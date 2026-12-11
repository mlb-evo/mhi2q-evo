#ifndef WIRELESS_PORTS_H
#define WIRELESS_PORTS_H
#include "../../common/carplay_video/receiver_ipc.h"
/* Dedicated diagnostic listeners; scripts/wireless_firewall.py checks the PF
 * profiles against these definitions. Do not borrow a port belonging to a stock service. */
#define WCP_CONTROL_PORT 42100
#define WCP_EVENT_PORT 42101
#define WCP_DATA_PORT 42102
#define WCP_TIMING_PORT 42103
#define WCP_VIDEO_PORT 42104
#define WCP_CLUSTER_PORT 42105
#define WCP_AUDIO100_DATA_PORT 42106
#define WCP_AUDIO100_CONTROL_PORT 42107
#define WCP_AUDIO101_DATA_PORT 42108
#define WCP_AUDIO101_CONTROL_PORT 42109
#define WCP_AUDIO102_DATA_PORT 42110
#define WCP_AUDIO102_CONTROL_PORT 42111
#define WCP_AUDIO103_DATA_PORT 42112
#define WCP_SETTINGS_PORT 42113
#if WCP_CLUSTER_PORT != CV_WIRELESS_PORT
#error Cluster service and firewall port definitions differ
#endif
#if defined(__QNXNTO__) || defined(WCP_TEST_FIXED_PORTS)
#define WCP_BIND_PORT(port) (port)
#else
/* Independent host simulations can run without reserving HU service ports. */
#define WCP_BIND_PORT(port) 0
#endif
#if WCP_VIDEO_PORT != CV_WIRELESS_MAIN_PORT
#error Main service port must match the firewall contract
#endif

#endif
