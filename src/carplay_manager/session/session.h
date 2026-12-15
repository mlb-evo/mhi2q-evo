#ifndef CARPLAY_SESSION_SESSION_H
#define CARPLAY_SESSION_SESSION_H
#include "event.h"
#include "hmi.h"
#include "lifetime.h"
#include "profile.h"
#include "streams.h"
#include "video.h"
/* Transport-independent AirPlay session state, one instance per transport
 * owner (user-approved session engine, step 1, 2026-11-10). The transport
 * keeps its channel, crypto, audio lane configuration and screen metadata
 * (UUIDs, enable flags) and reaches everything else here. */
struct cp_session {
    /* Phase machine and the whole-TEARDOWN drain deadline. */
    struct cp_session_lifetime lifetime;
    struct cp_record_state record;
    /* One monotonically increasing CSeq per event connection. */
    struct cp_event_state events;
    /* Outbound native HMI: batch being written and held reports. */
    struct cp_hmi_sender hmi;
    /* /info configuration freeze. */
    struct cp_profile_state profile;
    /* Accepted stream SETUP awaiting audio readiness. */
    struct cp_setup_pending setup;
    /* Identities exposed in the current key epoch. */
    struct cp_stream_ids ids;
    /* Playback V2 negotiation and its stream-130 control sessions. */
    struct cp_playback playback;
    /* Independent settings socket, streamID 2; retain identity after close. */
    struct {
        unsigned opened, known, id_present;
        uint64_t id;
    } settings;
    /* Screen lanes, indexed by CP_VIDEO_MAIN / CP_VIDEO_CLUSTER. */
    struct cp_video_lane_state screen[CP_VIDEO_SCREENS];
    struct cp_video_closer closer;
    struct cp_video_demand demand;
    /* viewAreas negotiated at the session SETUP. */
    unsigned view_areas;
    /* Screen of the screen command being written. */
    unsigned video_screen;
};
/* A fresh session in IDLE with no screen owner and an empty closer. */
void cp_session_init(struct cp_session *);
/* Control session release. The transport has already completed pending HMI
 * work, closed its lanes and flushed the closer. Clears the per-session state
 * (pending SETUP reply wiped, identities, RECORD milestones, events, HMI
 * sender, screen identities, demand, viewAreas, Playback V2 negotiation and
 * control sessions, drain deadline), thaws the
 * profile and applies event (CP_PHASE_DISCONNECT or CP_PHASE_END). */
void cp_session_release(struct cp_session *, enum cp_phase_event);
#endif
