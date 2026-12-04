#ifndef CARPLAY_SESSION_HMI_H
#define CARPLAY_SESSION_HMI_H
#include "../airplay/plist.h"
#include "../profile/hmi_platform.h"
#include <stddef.h>
#include <stdint.h>
/* Local momentary-button policy (reviewed xcertplay behavior), not a protocol
 * value: a next/previous press stays held at least this long after its report
 * is fully written. P5092 sends adjacent press/release RPCs for a skip. */
#define CP_HMI_MEDIA_HOLD_MS 50u
/* One outbound native HMI command sender for USB and WLAN (user-approved,
 * 2026-11-08). It owns the native batch being written, the held knob/button
 * report and the held Eso_Playback value. The transport owns readiness, the
 * event queue, CSeq/transaction state, video commands and diagnostics. */
/* Local bound: commands one engine pass may queue back to back (the native
 * queue holds no more). */
#define CP_HMI_PASS_COMMANDS DM_QUEUE_CAPACITY
struct cp_hmi_sender {
    /* Native batch of the last command queued in this pass; the earlier ones
     * complete with it once the last is fully written. */
    unsigned client, kind, events, media, queued;
    struct cp_hmi_request {
        unsigned client, kind, events;
    } earlier[CP_HMI_PASS_COMMANDS - 1];
    unsigned earlier_count;
    /* Held knob/button report and its owner. */
    unsigned buttons, input_client;
    int x, y;
    /* Held Eso_Playback value, its owner and the post-write hold deadline. */
    unsigned media_value, media_client;
    uint64_t media_release_at;
};
/* Transport queue result for an encoded command body in the writer. */
enum cp_hmi_queue {
    CP_HMI_QUEUE_OK,
    /* Not queued; the request completes with the error and sending continues. */
    CP_HMI_QUEUE_SKIP,
    /* Not queued; the request completes with the error and the session ends. */
    CP_HMI_QUEUE_FATAL
};
typedef enum cp_hmi_queue (*cp_hmi_queue_fn)(void *, struct bp_writer *, size_t size,
                                             unsigned *cseq, enum wd_error *error);
enum cp_hmi_step {
    CP_HMI_IDLE,   /* nothing to send now */
    CP_HMI_DONE,   /* a request was completed without sending */
    CP_HMI_QUEUED, /* *queued holds the native request now being written */
    CP_HMI_FATAL   /* a release could not be sent or the queue failed */
};
/* Takes at most one native request (or a synthesized release after input or
 * media ownership loss), encodes it into w and queues it. Called again in
 * the same pass it adds to the commands already queued (none after a media
 * key, which keeps its hold). */
enum cp_hmi_step cp_hmi_next(struct cp_hmi_sender *, const struct cp_hmi_platform *,
                             struct bp_writer *w, cp_hmi_queue_fn, void *, uint64_t now,
                             struct dm_request *queued);
/* The queued commands were fully written: complete them in order and start
 * a media hold. */
void cp_hmi_written(struct cp_hmi_sender *, const struct cp_hmi_platform *, unsigned cseq,
                    uint64_t now);
/* The queued command failed (write timeout, session close). */
void cp_hmi_fail(struct cp_hmi_sender *, const struct cp_hmi_platform *, enum wd_error,
                 unsigned cseq);
/* Session end: forget held reports; a new session starts neutral. */
void cp_hmi_reset(struct cp_hmi_sender *);
#endif
