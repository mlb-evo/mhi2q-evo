#ifndef CARPLAY_SESSION_PHASE_H
#define CARPLAY_SESSION_PHASE_H
/* One session phase machine for USB and WLAN (user-approved, 2026-11-09).
 * Internal state, never a wire value. Transports enter AUTHENTICATED through
 * their own handshake (WLAN pair-verify, USB MFi-SAP auth-setup) and keep
 * their channel I/O sub-states (pending helper results, writes in flight).
 *
 *   IDLE -connect-> CONNECTED -authenticate-> AUTHENTICATED -setup-> SESSION
 *   AUTHENTICATED/SESSION -close (whole TEARDOWN)-> CLOSING
 *   any but ENDED -disconnect-> IDLE (control session released; whether the
 *       attempt continues is transport policy: WLAN keeps it before SETUP)
 *   any -end-> ENDED (this session object is finished, USB session stop) */
enum cp_session_phase {
    CP_PHASE_IDLE,
    CP_PHASE_CONNECTED,
    CP_PHASE_AUTHENTICATED,
    CP_PHASE_SESSION,
    CP_PHASE_CLOSING,
    CP_PHASE_ENDED
};
enum cp_phase_event {
    CP_PHASE_CONNECT,
    CP_PHASE_AUTHENTICATE,
    CP_PHASE_SETUP,
    CP_PHASE_CLOSE,
    CP_PHASE_DISCONNECT,
    CP_PHASE_END
};
/* Applies one event; returns 0 and keeps the phase when it is not allowed. */
int cp_phase_advance(enum cp_session_phase *, enum cp_phase_event);
/* Authenticated: AUTHENTICATED, SESSION or CLOSING. */
int cp_phase_authenticated(enum cp_session_phase);
/* Session SETUP accepted: SESSION or CLOSING. */
int cp_phase_in_session(enum cp_session_phase);
/* Whole TEARDOWN draining or finished: CLOSING or ENDED. */
int cp_phase_finishing(enum cp_session_phase);
const char *cp_phase_name(enum cp_session_phase);

/* Control-channel requests by admission class. Transport handshake requests
 * (pairing, auth-setup) are admitted by the transport itself. */
enum cp_phase_request {
    CP_REQUEST_SESSION_SETUP,
    CP_REQUEST_STREAM_SETUP,
    CP_REQUEST_RECORD,
    CP_REQUEST_TEARDOWN,
    CP_REQUEST_COMMAND,
    CP_REQUEST_FEEDBACK,
    /* /info and the auxiliary requests (OPTIONS, /diag-info, *_PARAMETER). */
    CP_REQUEST_ANY_PHASE,
    CP_REQUEST_UNKNOWN
};
enum cp_admit_action {
    CP_ADMIT,
    /* Answer with status and keep the control session. */
    CP_ADMIT_REFUSE,
    /* Protocol order violation: end the control session. */
    CP_ADMIT_FAIL
};
struct cp_admission {
    enum cp_admit_action action;
    unsigned status;
};
/* One admission table for both transports, the WLAN one (user-approved,
 * 2026-11-09). Before authentication every session request is refused with
 * 403; after it, stream SETUP is refused with 400 and RECORD with 455 until
 * the session SETUP, while TEARDOWN, /command and /feedback are admitted. A
 * second session SETUP ends the control session. Unknown requests get 404.
 * CLOSING admits like SESSION (WLAN still reads its event channel while the
 * TEARDOWN reply drains; the control channel is not read). IDLE and ENDED
 * read no requests: anything there is a failure. */
struct cp_admission cp_phase_admit(enum cp_session_phase, enum cp_phase_request);
#endif
