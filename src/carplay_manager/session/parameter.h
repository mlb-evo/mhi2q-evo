#ifndef CARPLAY_SESSION_PARAMETER_H
#define CARPLAY_SESSION_PARAMETER_H
#include "../airplay/http.h"
#include "request.h"
#include "../profile/modes.h"
#include <stddef.h>
/* Auxiliary RTSP requests answered the same way on USB and WLAN
 * (user-approved, 2026-11-08): OPTIONS lists CP_SESSION_PUBLIC_METHODS,
 * POST /diag-info is acknowledged, GET_PARAMETER returns only the receiver
 * name and SET_PARAMETER sets nothing. None was seen in saved captures. */
#define CP_SESSION_DIAG_PATH "/diag-info"
#define CP_PARAMETER_TYPE_TEXT "text/parameters"
#define CP_PARAMETER_NAME "name"
#define CP_PARAMETER_PROPERTY "property"
#define CP_PARAMETER_VALUE "value"
#define CP_PARAMETER_LINE_END "\r\n"
#define CP_SESSION_PUBLIC_METHODS                                                                  \
    AP_HTTP_METHOD_SETUP ", " AP_HTTP_METHOD_RECORD ", " AP_HTTP_METHOD_TEARDOWN                   \
                         ", " AP_HTTP_METHOD_OPTIONS ", " AP_HTTP_METHOD_GET_PARAMETER             \
                         ", " AP_HTTP_METHOD_SET_PARAMETER ", " AP_HTTP_METHOD_POST                \
                         ", " AP_HTTP_METHOD_GET
/* Local bounds, not recovered Apple limits. */
enum { CP_PARAMETER_TEXT_BYTES = 512, CP_PARAMETER_LOG_NAME_BYTES = 64 };
/* Bounded log-safe identifier: characters outside [A-Za-z0-9_.-] become '?'. */
void cp_parameter_log_name(char out[CP_PARAMETER_LOG_NAME_BYTES + 1], const unsigned char *p,
                           size_t n);
/* Case-insensitive media type match; parameters after ';' are ignored. */
int cp_parameter_media_type(const char *actual, const char *expected);
/* GET_PARAMETER: validates the whole text body; a "name" request returns
 * "name: <receiver name>\r\n" in out. Returns the RTSP status. */
unsigned cp_parameter_get(const struct ap_http_request *, const unsigned char *body,
                          const char *receiver_name, unsigned char *out, size_t capacity,
                          size_t *size);
/* SET_PARAMETER: no native setter exists, so a valid property is refused
 * rather than acknowledged without effect. Returns the RTSP status. */
unsigned cp_parameter_set(const struct ap_http_request *, const unsigned char *body);
/* Auxiliary routes, by RTSP method (POST /diag-info by method and path):
 * CP_ROUTE_OPTIONS, CP_ROUTE_DIAG_INFO, CP_ROUTE_GET_PARAMETER or
 * CP_ROUTE_SET_PARAMETER; CP_ROUTE_NOT_FOUND for any other request. */
enum cp_session_route cp_session_auxiliary_route(const struct ap_http_request *);
/* Local bound: "name: <receiver name>\r\n" for the longest configured name. */
enum {
    CP_PARAMETER_REPLY_BYTES =
        DM_CONFIG_NAME_BYTES + sizeof(CP_PARAMETER_NAME) + sizeof(CP_PARAMETER_LINE_END) + 2
};
struct cp_auxiliary_reply {
    unsigned status;
    /* CP_PARAMETER_TYPE_TEXT for GET_PARAMETER, otherwise NULL (no body). */
    const char *type;
    size_t size;
    unsigned char body[CP_PARAMETER_REPLY_BYTES];
};
/* One reply for an auxiliary route on either transport; transports keep the
 * channel, admission checks, headers and request logging. Returns 0 for a
 * route that is not auxiliary. */
int cp_session_auxiliary(enum cp_session_route, const struct ap_http_request *,
                         const unsigned char *body, const char *receiver_name,
                         struct cp_auxiliary_reply *);
#endif
