#include "hmi.h"
#include "../input/knob_protocol.h"
#include "../input/playback_protocol.h"
#include <string.h>
static void complete(const struct cp_hmi_platform *p, unsigned client, unsigned kind,
                     unsigned events, enum wd_error error, unsigned cseq) {
    if (p && p->complete && client) {
        p->complete(p->context, client, kind, events, error, cseq, 0);
    }
}
static void release_request(struct dm_request *q, int argument) {
    memset(q, 0, sizeof(*q));
    q->kind = DM_COMMAND_BUTTON;
    q->argument = argument;
    q->button_state = DM_BUTTON_RELEASED;
}
enum cp_hmi_step cp_hmi_next(struct cp_hmi_sender *s, const struct cp_hmi_platform *p,
                             struct bp_writer *w, cp_hmi_queue_fn queue, void *context,
                             uint64_t now, struct dm_request *out) {
    struct dm_request q;
    int media_release =
        s->media_value && (!p->media_owner || !p->media_owner(p->context, s->media_client));
    if (!media_release && s->media_release_at && now < s->media_release_at) {
        return CP_HMI_IDLE;
    }
    int release = !media_release && (s->buttons || s->x || s->y) && p->input_owner &&
                  !p->input_owner(p->context, s->input_client);
    if (media_release) {
        release_request(&q, s->media_value == CPB_NEXT ? DM_BUTTON_SKIP_FORWARD
                                                       : DM_BUTTON_SKIP_BACKWARD);
    } else if (release) {
        release_request(&q, DM_BUTTON_SELECT);
    } else if (!p->take || !p->take(p->context, &q)) {
        return CP_HMI_IDLE;
    }
    int synthesized = media_release || release;
    int media = dm_media_button(&q);
    unsigned value = CPB_RELEASE;
    if (media) {
        if (!dm_media_report(&q, s->media_value, &value)) {
            complete(p, q.client, q.kind, q.input_events, WD_ERR_ENCODE, 0);
            return synthesized ? CP_HMI_FATAL : CP_HMI_DONE;
        }
        if (value == s->media_value) {
            /* Repeated press and unpaired release have no report edge. */
            complete(p, q.client, q.kind, q.input_events, WD_OK, 0);
            return CP_HMI_DONE;
        }
    }
    int input = !media && (q.kind == DM_COMMAND_BUTTON || q.kind == DM_COMMAND_ROTARY);
    unsigned char report[CK_REPORT_SIZE] = {0};
    size_t n;
    if (media   ? !dm_encode_playback(w, value, &n)
        : input ? ((!release && !dm_input_report(&q, s->buttons, s->x, s->y, report)) ||
                   !dm_encode_input(w, report, &n))
                : !dm_encode(w, &q, &n)) {
        complete(p, q.client, q.kind, q.input_events, WD_ERR_ENCODE, 0);
        /* A lost release must retire the session rather than leave a key held. */
        return synthesized ? CP_HMI_FATAL : CP_HMI_DONE;
    }
    unsigned cseq = 0;
    enum wd_error error = WD_ERR_EVENT_QUEUE;
    enum cp_hmi_queue queued = queue(context, w, n, &cseq, &error);
    if (queued != CP_HMI_QUEUE_OK) {
        complete(p, q.client, q.kind, q.input_events, error, cseq);
        return queued == CP_HMI_QUEUE_SKIP && !synthesized ? CP_HMI_DONE : CP_HMI_FATAL;
    }
    if (s->queued && s->earlier_count < CP_HMI_PASS_COMMANDS - 1) {
        s->earlier[s->earlier_count++] = (struct cp_hmi_request){s->client, s->kind, s->events};
    }
    s->queued = 1;
    s->client = q.client;
    s->kind = q.kind;
    s->events = q.input_events;
    s->media = (unsigned)media;
    if (media) {
        s->media_value = value;
        s->media_client = value != CPB_RELEASE ? q.client : 0;
    }
    if (input) {
        s->input_client = q.client;
        s->buttons = report[CK_BUTTONS];
        s->x = (signed char)report[CK_X];
        s->y = (signed char)report[CK_Y];
    }
    if (out) {
        *out = q;
    }
    return CP_HMI_QUEUED;
}
static void clear_batch(struct cp_hmi_sender *s) {
    s->client = s->kind = s->events = s->media = s->queued = s->earlier_count = 0;
}
static void complete_all(const struct cp_hmi_sender *s, const struct cp_hmi_platform *p,
                         enum wd_error error, unsigned cseq) {
    for (unsigned i = 0; i < s->earlier_count; ++i) {
        complete(p, s->earlier[i].client, s->earlier[i].kind, s->earlier[i].events, error, cseq);
    }
    complete(p, s->client, s->kind, s->events, error, cseq);
}
void cp_hmi_written(struct cp_hmi_sender *s, const struct cp_hmi_platform *p, unsigned cseq,
                    uint64_t now) {
    complete_all(s, p, WD_OK, cseq);
    if (s->media) {
        /* The hold starts once the press report is fully written. */
        s->media_release_at = s->media_value != CPB_RELEASE ? now + CP_HMI_MEDIA_HOLD_MS : 0;
    }
    clear_batch(s);
}
void cp_hmi_fail(struct cp_hmi_sender *s, const struct cp_hmi_platform *p, enum wd_error error,
                 unsigned cseq) {
    complete_all(s, p, error, cseq);
    clear_batch(s);
}
void cp_hmi_reset(struct cp_hmi_sender *s) {
    memset(s, 0, sizeof(*s));
}
