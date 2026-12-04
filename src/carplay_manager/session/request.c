#include "request.h"
#include "../profile/commands.h"
#include "../profile/audio_feedback.h"
#include "parameter.h"
#include <string.h>
enum cp_session_route cp_session_route(const struct ap_http_request *q) {
    if (ap_http_path_is(q->path, WC_PATH)) {
        return CP_ROUTE_COMMAND;
    }
    if (ap_http_path_is(q->path, WFB_PATH)) {
        return CP_ROUTE_FEEDBACK;
    }
    enum cp_session_route auxiliary = cp_session_auxiliary_route(q);
    if (auxiliary != CP_ROUTE_NOT_FOUND) {
        return auxiliary;
    }
    if (!strcmp(q->method, AP_HTTP_METHOD_SETUP)) {
        return CP_ROUTE_SETUP;
    }
    if (!strcmp(q->method, AP_HTTP_METHOD_RECORD)) {
        return CP_ROUTE_RECORD;
    }
    if (!strcmp(q->method, AP_HTTP_METHOD_TEARDOWN)) {
        return CP_ROUTE_TEARDOWN;
    }
    return CP_ROUTE_NOT_FOUND;
}
enum cp_phase_request cp_session_request_class(enum cp_session_route route, int session_setup) {
    switch (route) {
    case CP_ROUTE_SETUP:
        return session_setup ? CP_REQUEST_SESSION_SETUP : CP_REQUEST_STREAM_SETUP;
    case CP_ROUTE_RECORD:
        return CP_REQUEST_RECORD;
    case CP_ROUTE_TEARDOWN:
        return CP_REQUEST_TEARDOWN;
    case CP_ROUTE_COMMAND:
        return CP_REQUEST_COMMAND;
    case CP_ROUTE_FEEDBACK:
        return CP_REQUEST_FEEDBACK;
    case CP_ROUTE_OPTIONS:
    case CP_ROUTE_DIAG_INFO:
    case CP_ROUTE_GET_PARAMETER:
    case CP_ROUTE_SET_PARAMETER:
        return CP_REQUEST_ANY_PHASE;
    default:
        return CP_REQUEST_UNKNOWN;
    }
}
