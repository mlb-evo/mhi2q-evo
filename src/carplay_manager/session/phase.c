#include "phase.h"
#include "../airplay/http.h"
int cp_phase_advance(enum cp_session_phase *phase, enum cp_phase_event event) {
    enum cp_session_phase from = *phase, to;
    switch (event) {
    case CP_PHASE_CONNECT:
        if (from != CP_PHASE_IDLE) {
            return 0;
        }
        to = CP_PHASE_CONNECTED;
        break;
    case CP_PHASE_AUTHENTICATE:
        if (from != CP_PHASE_CONNECTED) {
            return 0;
        }
        to = CP_PHASE_AUTHENTICATED;
        break;
    case CP_PHASE_SETUP:
        if (from != CP_PHASE_AUTHENTICATED) {
            return 0;
        }
        to = CP_PHASE_SESSION;
        break;
    case CP_PHASE_CLOSE:
        if (from != CP_PHASE_AUTHENTICATED && from != CP_PHASE_SESSION) {
            return 0;
        }
        to = CP_PHASE_CLOSING;
        break;
    case CP_PHASE_DISCONNECT:
        if (from == CP_PHASE_ENDED) {
            return 0;
        }
        to = CP_PHASE_IDLE;
        break;
    case CP_PHASE_END:
        to = CP_PHASE_ENDED;
        break;
    default:
        return 0;
    }
    *phase = to;
    return 1;
}
int cp_phase_authenticated(enum cp_session_phase phase) {
    return phase == CP_PHASE_AUTHENTICATED || phase == CP_PHASE_SESSION ||
           phase == CP_PHASE_CLOSING;
}
int cp_phase_in_session(enum cp_session_phase phase) {
    return phase == CP_PHASE_SESSION || phase == CP_PHASE_CLOSING;
}
int cp_phase_finishing(enum cp_session_phase phase) {
    return phase == CP_PHASE_CLOSING || phase == CP_PHASE_ENDED;
}
const char *cp_phase_name(enum cp_session_phase phase) {
    static const char *const names[] = {[CP_PHASE_IDLE] = "idle",
                                        [CP_PHASE_CONNECTED] = "connected",
                                        [CP_PHASE_AUTHENTICATED] = "authenticated",
                                        [CP_PHASE_SESSION] = "session",
                                        [CP_PHASE_CLOSING] = "closing",
                                        [CP_PHASE_ENDED] = "ended"};
    return (unsigned)phase < sizeof(names) / sizeof(names[0]) ? names[phase] : "invalid";
}
struct cp_admission cp_phase_admit(enum cp_session_phase phase, enum cp_phase_request request) {
    static const struct cp_admission admit = {CP_ADMIT, AP_HTTP_RESPONSE_OK},
                                     fail = {CP_ADMIT_FAIL, AP_HTTP_RESPONSE_BAD_REQUEST},
                                     forbidden = {CP_ADMIT_REFUSE, AP_HTTP_RESPONSE_FORBIDDEN},
                                     not_found = {CP_ADMIT_REFUSE, AP_HTTP_RESPONSE_NOT_FOUND};
    if (phase == CP_PHASE_IDLE || phase == CP_PHASE_ENDED) {
        return fail;
    }
    switch (request) {
    case CP_REQUEST_ANY_PHASE:
        return admit;
    case CP_REQUEST_UNKNOWN:
        return not_found;
    default:
        break;
    }
    if (phase == CP_PHASE_CONNECTED) {
        return forbidden;
    }
    switch (request) {
    case CP_REQUEST_SESSION_SETUP:
        return phase == CP_PHASE_AUTHENTICATED ? admit : fail;
    case CP_REQUEST_STREAM_SETUP:
        return cp_phase_in_session(phase)
                   ? admit
                   : (struct cp_admission){CP_ADMIT_REFUSE, AP_HTTP_RESPONSE_BAD_REQUEST};
    case CP_REQUEST_RECORD:
        return cp_phase_in_session(phase)
                   ? admit
                   : (struct cp_admission){CP_ADMIT_REFUSE, AP_HTTP_RESPONSE_INVALID_STATE};
    default:
        return admit;
    }
}
