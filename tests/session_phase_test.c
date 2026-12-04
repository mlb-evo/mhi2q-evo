/* Session phase machine and the shared admission table: literal phases,
 * events and RTSP statuses, independent of the transports. */
#include "../src/carplay_manager/session/phase.h"
#include "../src/carplay_manager/session/request.h"
#include <assert.h>
#include <string.h>
static enum cp_session_phase after(enum cp_session_phase from, enum cp_phase_event event, int *ok) {
    *ok = cp_phase_advance(&from, event);
    return from;
}
static void admits(enum cp_session_phase phase, enum cp_phase_request request,
                   enum cp_admit_action action, unsigned status) {
    struct cp_admission a = cp_phase_admit(phase, request);
    assert(a.action == action);
    if (action == CP_ADMIT_REFUSE) {
        assert(a.status == status);
    }
}
int main(void) {
    int ok;
    /* The forward path. */
    assert(after(CP_PHASE_IDLE, CP_PHASE_CONNECT, &ok) == CP_PHASE_CONNECTED && ok);
    assert(after(CP_PHASE_CONNECTED, CP_PHASE_AUTHENTICATE, &ok) == CP_PHASE_AUTHENTICATED && ok);
    assert(after(CP_PHASE_AUTHENTICATED, CP_PHASE_SETUP, &ok) == CP_PHASE_SESSION && ok);
    assert(after(CP_PHASE_SESSION, CP_PHASE_CLOSE, &ok) == CP_PHASE_CLOSING && ok);
    /* Whole TEARDOWN is admitted before the session SETUP too. */
    assert(after(CP_PHASE_AUTHENTICATED, CP_PHASE_CLOSE, &ok) == CP_PHASE_CLOSING && ok);
    /* Refused events keep the phase. */
    assert(after(CP_PHASE_CONNECTED, CP_PHASE_CONNECT, &ok) == CP_PHASE_CONNECTED && !ok);
    assert(after(CP_PHASE_IDLE, CP_PHASE_AUTHENTICATE, &ok) == CP_PHASE_IDLE && !ok);
    assert(after(CP_PHASE_AUTHENTICATED, CP_PHASE_AUTHENTICATE, &ok) == CP_PHASE_AUTHENTICATED &&
           !ok);
    assert(after(CP_PHASE_CONNECTED, CP_PHASE_SETUP, &ok) == CP_PHASE_CONNECTED && !ok);
    assert(after(CP_PHASE_SESSION, CP_PHASE_SETUP, &ok) == CP_PHASE_SESSION && !ok);
    assert(after(CP_PHASE_CONNECTED, CP_PHASE_CLOSE, &ok) == CP_PHASE_CONNECTED && !ok);
    assert(after(CP_PHASE_CLOSING, CP_PHASE_CLOSE, &ok) == CP_PHASE_CLOSING && !ok);
    /* Release returns to IDLE from anything but ENDED; END is terminal. */
    for (int p = CP_PHASE_IDLE; p <= CP_PHASE_CLOSING; ++p) {
        assert(after((enum cp_session_phase)p, CP_PHASE_DISCONNECT, &ok) == CP_PHASE_IDLE && ok);
        assert(after((enum cp_session_phase)p, CP_PHASE_END, &ok) == CP_PHASE_ENDED && ok);
    }
    assert(after(CP_PHASE_ENDED, CP_PHASE_DISCONNECT, &ok) == CP_PHASE_ENDED && !ok);
    assert(after(CP_PHASE_ENDED, CP_PHASE_CONNECT, &ok) == CP_PHASE_ENDED && !ok);
    /* Predicates. */
    assert(!cp_phase_authenticated(CP_PHASE_CONNECTED) &&
           cp_phase_authenticated(CP_PHASE_AUTHENTICATED) &&
           cp_phase_authenticated(CP_PHASE_CLOSING) && !cp_phase_authenticated(CP_PHASE_ENDED));
    assert(!cp_phase_in_session(CP_PHASE_AUTHENTICATED) && cp_phase_in_session(CP_PHASE_SESSION) &&
           cp_phase_in_session(CP_PHASE_CLOSING) && !cp_phase_in_session(CP_PHASE_IDLE));
    assert(!cp_phase_finishing(CP_PHASE_SESSION) && cp_phase_finishing(CP_PHASE_CLOSING) &&
           cp_phase_finishing(CP_PHASE_ENDED));
    assert(!strcmp(cp_phase_name(CP_PHASE_AUTHENTICATED), "authenticated"));
    /* Admission, the WLAN table: before authentication every session request
     * is 403; /info and auxiliary requests in any phase; unknown 404. */
    for (int q = CP_REQUEST_SESSION_SETUP; q <= CP_REQUEST_FEEDBACK; ++q) {
        admits(CP_PHASE_CONNECTED, (enum cp_phase_request)q, CP_ADMIT_REFUSE, 403);
    }
    for (int p = CP_PHASE_CONNECTED; p <= CP_PHASE_CLOSING; ++p) {
        admits((enum cp_session_phase)p, CP_REQUEST_ANY_PHASE, CP_ADMIT, 0);
        admits((enum cp_session_phase)p, CP_REQUEST_UNKNOWN, CP_ADMIT_REFUSE, 404);
    }
    admits(CP_PHASE_AUTHENTICATED, CP_REQUEST_SESSION_SETUP, CP_ADMIT, 0);
    admits(CP_PHASE_AUTHENTICATED, CP_REQUEST_STREAM_SETUP, CP_ADMIT_REFUSE, 400);
    admits(CP_PHASE_AUTHENTICATED, CP_REQUEST_RECORD, CP_ADMIT_REFUSE, 455);
    admits(CP_PHASE_AUTHENTICATED, CP_REQUEST_TEARDOWN, CP_ADMIT, 0);
    admits(CP_PHASE_AUTHENTICATED, CP_REQUEST_COMMAND, CP_ADMIT, 0);
    admits(CP_PHASE_AUTHENTICATED, CP_REQUEST_FEEDBACK, CP_ADMIT, 0);
    for (int p = CP_PHASE_SESSION; p <= CP_PHASE_CLOSING; ++p) {
        admits((enum cp_session_phase)p, CP_REQUEST_SESSION_SETUP, CP_ADMIT_FAIL, 0);
        for (int q = CP_REQUEST_STREAM_SETUP; q <= CP_REQUEST_FEEDBACK; ++q) {
            admits((enum cp_session_phase)p, (enum cp_phase_request)q, CP_ADMIT, 0);
        }
    }
    admits(CP_PHASE_IDLE, CP_REQUEST_ANY_PHASE, CP_ADMIT_FAIL, 0);
    admits(CP_PHASE_ENDED, CP_REQUEST_COMMAND, CP_ADMIT_FAIL, 0);
    /* Route classes. */
    assert(cp_session_request_class(CP_ROUTE_SETUP, 1) == CP_REQUEST_SESSION_SETUP);
    assert(cp_session_request_class(CP_ROUTE_SETUP, 0) == CP_REQUEST_STREAM_SETUP);
    assert(cp_session_request_class(CP_ROUTE_RECORD, 0) == CP_REQUEST_RECORD);
    assert(cp_session_request_class(CP_ROUTE_TEARDOWN, 0) == CP_REQUEST_TEARDOWN);
    assert(cp_session_request_class(CP_ROUTE_COMMAND, 0) == CP_REQUEST_COMMAND);
    assert(cp_session_request_class(CP_ROUTE_FEEDBACK, 0) == CP_REQUEST_FEEDBACK);
    assert(cp_session_request_class(CP_ROUTE_OPTIONS, 0) == CP_REQUEST_ANY_PHASE);
    assert(cp_session_request_class(CP_ROUTE_SET_PARAMETER, 0) == CP_REQUEST_ANY_PHASE);
    assert(cp_session_request_class(CP_ROUTE_NOT_FOUND, 0) == CP_REQUEST_UNKNOWN);
    return 0;
}
