#ifndef CARPLAY_SESSION_ENGINE_H
#define CARPLAY_SESSION_ENGINE_H
#include "session.h"
#include "command.h"
#include "request.h"
#include "feedback.h"
#include "../airplay/clock.h"
#include "channel.h"
/* Shared session engine for USB and WLAN (see the divergence audit). The
 * transport keeps channels, handshake, /info and the session SETUP. Request
 * callbacks get context; lane, feedback and pending-SETUP callbacks get owner.
 * Optional callbacks may be NULL. */
/* The streams a transport carries, one table for TEARDOWN, SETUP readiness,
 * rollback and reply fields (shared since 2026-11-10). index is the screen
 * (core.screen) or the audio lane; OTHER streams are transport-owned. */
enum cp_stream_kind { CP_STREAM_SCREEN, CP_STREAM_AUDIO, CP_STREAM_OTHER };
struct cp_stream_entry {
    uint64_t type;
    enum cp_stream_kind kind;
    unsigned index, reply_fields;
};
struct cp_session_port {
    void *context, *owner;
    /* Queues the reply to the current request; type may be NULL. */
    int (*reply)(void *, unsigned status, const char *type, const unsigned char *body, size_t size);
    /* Diagnostics: parsed body (NULL when absent) and stage. */
    void (*body_diagnostic)(void *, const char *stage, const struct bp_view *);
    void (*stage_diagnostic)(void *, const char *stage);
    /* Transport authorization for /command beyond the phase. */
    int (*authorised)(void *);
    /* SETUP: the transport admits and prepares it. */
    int (*setup)(void *, const struct ap_http_request *, const unsigned char *body);
    /* The channel replies are queued on (RECORD delivery boundary). */
    const struct cp_channel *queue;
    /* Streams, the audio lanes, screen and OTHER stream closes (owner);
     * lane_capacity bounds selective TEARDOWN; withdraw runs at whole
     * TEARDOWN. */
    const struct cp_stream_entry *streams;
    unsigned stream_count, lane_capacity;
    const struct cp_audio_engine *audio;
    void (*close_screen)(void *, unsigned screen, const char *reason);
    void (*close_other)(void *, uint64_t type);
    void (*withdraw)(void *);
    const struct cp_command_policy *command;
    /* /command: native HMI (text input, modes) and the channel name logged. */
    const struct cp_hmi_platform *hmi;
    const char *channel;
    /* /feedback. */
    struct bp_writer *writer;
    const struct airplay_clock *clock;
    /* GET_PARAMETER name; body diagnostics of the other auxiliary requests. */
    const char *receiver_name;
    void (*auxiliary_diagnostic)(void *, const char *source, const struct ap_http_request *,
                                 const unsigned char *body);
    /* Stream SETUP: parse table and bound, per-entry open (admission and
     * resources). */
    const struct ap_setup_policy *setup_policy;
    unsigned setup_capacity;
    struct cp_setup_result (*stream_open)(void *, const struct ap_setup_descriptor *,
                                          struct setup_stream *);
    uint64_t data_stream_id;
    /* Independent settings data socket. Open must bind before returning 200. */
    unsigned (*settings_open)(void *, const struct ap_setup_descriptor *, struct setup_stream *);
    void (*settings_close)(void *);
    /* Playback V2 receiver-side player; NULL answers its messages 503. */
    const struct cp_playback_player *player;
    void (*playback_closed)(void *, uint64_t stream);
    void (*stream_accepted)(void *, const struct setup_stream *);
    void (*setup_completed)(void *, unsigned status, unsigned streams);
};
/* Control bytes written: a RECORD reply is delivered once its last byte is.
 * 1 when it has just been delivered. */
int cp_session_control_written(struct cp_session *, const struct cp_channel *, uint64_t now);
/* Routes one session request; 0 when the control session must end. */
int cp_session_handle(struct cp_session *, const struct cp_session_port *,
                      const struct ap_http_request *, const unsigned char *body, uint64_t now);
/* Stream SETUP of an admitted body: entries in request order, every accepted
 * stream listed, else the last refusal. With videoPlayback negotiated a
 * Playback V2 type-130 entry opens a session-owned control stream (reply
 * {type, streamID}, no dataPort) before the transport sees it. With audio
 * still preparing the reply waits in core.setup; an unencodable reply rolls
 * back and returns 0. */
int cp_session_stream_setup(struct cp_session *, const struct cp_session_port *,
                            const struct bp_view *, unsigned streams);
/* Sends the deferred reply once audio has started, or 503 after rollback. */
int cp_session_stream_setup_complete(struct cp_session *, const struct cp_session_port *);
/* Screen lanes, one policy for both transports (2026-11-10): an owner with a
 * port is admitted and its open logged; a close detaches the owner into the
 * close pool (generation: the SI generation, 0 on USB) and forgets its demand;
 * an owner that ends closes its screen. */
int cp_session_screen_open(struct cp_session *, unsigned screen, struct cv_request *,
                           uint64_t generation, cv_progress_fn, void *);
void cp_session_screen_close(struct cp_session *, unsigned screen, uint64_t generation,
                             const char *reason);
/* Close pool progress and owner events. */
void cp_session_screens_tick(struct cp_session *, uint64_t generation, uint64_t now);
/* Session end: both screens close and the pool is flushed. */
void cp_session_screens_end(struct cp_session *, uint64_t generation, uint64_t now);
/* Event-channel scheduling: one transaction written at a time, screen
 * commands (VIDEO) before native HMI commands (COMMAND). A COMMAND
 * transaction is one command, or a burst of knob/button input queued in one
 * pass. Local policy. */
#define CP_EVENT_VIDEO_WRITE_TIMEOUT_MS 2000u
#define CP_EVENT_PERMISSION_WRITE_TIMEOUT_MS 2000u
enum { CP_EVENT_HEADER_BYTES = 256 };
struct cp_event_port {
    void *context;
    /* Appends a record; boundary is its absolute write end. */
    cp_event_emit_fn emit;
    struct bp_writer *writer;
    const struct cp_hmi_platform *hmi;
    /* A screen command may be queued now (event channel open). */
    int (*video_ready)(void *);
    /* Negotiated SETUP and a ready event channel suffice; RECORD is not required. */
    int (*permission_ready)(void *);
    /* Screen UUID for a screen command; NULL when unavailable. */
    const char *(*screen_uuid)(void *, unsigned screen);
    /* A screen command could not be queued or timed out: close its lane. */
    void (*screen_failed)(void *, unsigned screen);
    /* An HMI command may be queued now; the transport may note why not. */
    int (*command_ready)(void *);
    /* Diagnostics for a queued HMI command (optional). */
    void (*command_queued)(void *, const struct dm_request *, unsigned cseq);
};
/* Next CSeq while nothing is written; 0 otherwise or when exhausted
 * (events.exhausted: the session must close). */
unsigned cp_session_event_cseq(struct cp_session *);
/* Write deadlines only; 0 after a timeout (the session must end). */
int cp_session_event_deadlines(struct cp_session *, const struct cp_event_port *, uint64_t now);
/* Publish newest permission once negotiated and event-ready; retain early
 * changes and suppress values already written. 0 closes on failure/timeout. */
int cp_session_playback_step(struct cp_session *, const struct cp_event_port *, uint64_t now);
void cp_session_playback_written(struct cp_session *);
/* Queues the next screen command; 0 after screen_failed (session ends). */
int cp_session_video_step(struct cp_session *, const struct cp_event_port *, uint64_t now);
/* Queues the next native HMI command; 0 when the session must end. */
int cp_session_command_step(struct cp_session *, const struct cp_event_port *, uint64_t now);
/* The pending COMMAND or VIDEO record was fully written. */
void cp_session_command_written(struct cp_session *, const struct cp_hmi_platform *, uint64_t now);
void cp_session_video_written(struct cp_session *);
/* /command on either channel: 403 by phase or authorization; a non-POST
 * method is acknowledged without dispatch. With videoPlayback negotiated an
 * X-Apple-StreamID in the Playback V2 namespace routes to that control
 * session (400 invalid header, 404 closed stream); any other request keeps
 * the legacy dispatch. */
int cp_session_command(struct cp_session *, const struct cp_session_port *,
                       const struct ap_http_request *, const unsigned char *body);
/* The event channel, one rule for USB and WLAN (user-approved 2026-11-10,
 * the WLAN rule). One write of the queued bytes; written bytes complete
 * event commands. 0 after a socket failure (*io, *error) or a failed
 * completion. */
int cp_session_event_flush(struct cp_session *, struct cp_channel *,
                           const struct cp_event_delivery_policy *, void *context, uint64_t now,
                           enum cp_io *io, int *error);
/* One request or phone reply from the event channel: replies own nothing
 * and are only logged; /command goes to the engine (port replies queue on
 * the channel); everything else is acknowledged 200. */
int cp_session_event_request(struct cp_session *, struct cp_channel *,
                             const struct cp_session_port *, const struct ap_http_request *,
                             const unsigned char *body);
#endif
