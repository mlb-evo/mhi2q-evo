#ifndef CARPLAY_SESSION_REQUEST_H
#define CARPLAY_SESSION_REQUEST_H
#include "../airplay/http.h"
#include "phase.h"
/* One session request table for USB and WLAN control channels. Transports
 * handle their own pre-session requests (pairing, auth-setup, /info) and
 * channel/authorization checks before routing. /command and /feedback match
 * by path, as WLAN did; POST /diag-info by method and path; the other routes
 * match by RTSP method. */
enum cp_session_route {
    CP_ROUTE_NOT_FOUND,
    CP_ROUTE_COMMAND,
    CP_ROUTE_FEEDBACK,
    CP_ROUTE_OPTIONS,
    CP_ROUTE_SETUP,
    CP_ROUTE_RECORD,
    CP_ROUTE_TEARDOWN,
    CP_ROUTE_DIAG_INFO,
    CP_ROUTE_GET_PARAMETER,
    CP_ROUTE_SET_PARAMETER
};
enum cp_session_route cp_session_route(const struct ap_http_request *);
/* Admission class of a routed request. session_setup is nonzero for a SETUP
 * whose body parses and carries no streams (the caller parses the body). */
enum cp_phase_request cp_session_request_class(enum cp_session_route, int session_setup);
#endif
