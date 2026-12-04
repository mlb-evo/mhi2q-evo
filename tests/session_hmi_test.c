#include "../src/carplay_manager/session/hmi.h"
#include "../src/carplay_manager/input/knob_protocol.h"
#include "../src/carplay_manager/input/playback_protocol.h"
#include <assert.h>
#include <string.h>
/* Native fake: a queue of requests, ownership switches and completion log. */
struct fixture {
    struct dm_request queue[16];
    unsigned head, count, input_owner, media_owner, queue_result, cseq, queued;
    unsigned completed, last_client, last_events;
    enum wd_error last_error;
};
static int take(void *context, struct dm_request *q) {
    struct fixture *f = context;
    if (f->head == f->count) {
        return 0;
    }
    *q = f->queue[f->head++];
    return 1;
}
static int input_owner(void *context, unsigned client) {
    return ((struct fixture *)context)->input_owner && client;
}
static int media_owner(void *context, unsigned client) {
    return ((struct fixture *)context)->media_owner && client;
}
static void complete(void *context, unsigned client, unsigned kind, unsigned events,
                     enum wd_error error, unsigned cseq, int detail) {
    struct fixture *f = context;
    (void)kind;
    (void)cseq;
    assert(!detail);
    f->completed += events ? events : 1;
    f->last_client = client;
    f->last_events = events;
    f->last_error = error;
}
static enum cp_hmi_queue queue(void *context, struct bp_writer *w, size_t n, unsigned *cseq,
                               enum wd_error *error) {
    struct fixture *f = context;
    assert(w && n);
    *cseq = ++f->cseq;
    *error = WD_ERR_EVENT_QUEUE;
    ++f->queued;
    return (enum cp_hmi_queue)f->queue_result;
}
static void push(struct fixture *f, unsigned client, unsigned kind, int argument, int state) {
    struct dm_request q;
    memset(&q, 0, sizeof(q));
    q.client = client;
    q.kind = kind;
    q.argument = argument;
    q.button_state = state;
    f->queue[f->count++] = q;
}
int main(void) {
    struct fixture f;
    memset(&f, 0, sizeof(f));
    f.input_owner = f.media_owner = 1;
    const struct cp_hmi_platform p = {&f, take, input_owner, NULL, NULL, complete, media_owner};
    struct cp_hmi_sender s;
    struct bp_writer w;
    struct dm_request out;
    cp_hmi_reset(&s);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 0, &out) == CP_HMI_IDLE);
    /* Next press: Eso_Playback 5, held 50 ms after the full write. */
    push(&f, 7, DM_COMMAND_BUTTON, DM_BUTTON_SKIP_FORWARD, DM_BUTTON_PRESSED);
    push(&f, 7, DM_COMMAND_BUTTON, DM_BUTTON_SKIP_FORWARD, DM_BUTTON_PRESSED);
    push(&f, 7, DM_COMMAND_BUTTON, DM_BUTTON_SKIP_FORWARD, DM_BUTTON_RELEASED);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 100, &out) == CP_HMI_QUEUED);
    assert(s.media && s.media_value == 5 && s.media_client == 7 && !f.completed);
    cp_hmi_written(&s, &p, 1, 200);
    assert(f.completed == 1 && f.last_error == WD_OK && s.media_release_at == 250 && !s.client);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 249, &out) == CP_HMI_IDLE);
    /* Repeated press has no edge; no automatic release after the hold. */
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 250, &out) == CP_HMI_DONE);
    assert(f.queued == 1 && f.completed == 2 && s.media_value == 5);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 250, &out) == CP_HMI_QUEUED && !s.media_value);
    cp_hmi_written(&s, &p, 2, 260);
    assert(!s.media_release_at && f.completed == 3);
    /* Unpaired release is completed without a report. */
    push(&f, 7, DM_COMMAND_BUTTON, DM_BUTTON_SKIP_BACKWARD, DM_BUTTON_RELEASED);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 300, &out) == CP_HMI_DONE && f.queued == 2);
    /* Media owner loss synthesizes the release even during the hold. */
    push(&f, 7, DM_COMMAND_BUTTON, DM_BUTTON_SKIP_BACKWARD, DM_BUTTON_PRESSED);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 300, &out) == CP_HMI_QUEUED && s.media_value == 6);
    cp_hmi_written(&s, &p, 3, 310);
    f.media_owner = 0;
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 311, &out) == CP_HMI_QUEUED);
    assert(!out.client && !s.media_value && !s.media_client);
    cp_hmi_written(&s, &p, 4, 320);
    f.media_owner = 1;
    /* Knob press is held; input owner loss synthesizes its release. */
    push(&f, 9, DM_COMMAND_BUTTON, DM_BUTTON_SELECT, DM_BUTTON_PRESSED);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 400, &out) == CP_HMI_QUEUED);
    assert(s.buttons && s.input_client == 9 && !s.media);
    cp_hmi_written(&s, &p, 5, 410);
    f.input_owner = 0;
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 420, &out) == CP_HMI_QUEUED && !out.client);
    assert(!s.buttons);
    cp_hmi_written(&s, &p, 6, 430);
    f.input_owner = 1;
    /* A skipped queue completes the batch and continues; a lost release ends it. */
    push(&f, 11, DM_COMMAND_UI, 0, 0);
    f.queue[f.count - 1].input_events = 3;
    f.queue_result = CP_HMI_QUEUE_SKIP;
    unsigned before = f.completed;
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 500, &out) == CP_HMI_DONE);
    assert(f.completed == before + 3 && f.last_error == WD_ERR_EVENT_QUEUE && f.last_client == 11);
    f.queue_result = CP_HMI_QUEUE_OK;
    push(&f, 9, DM_COMMAND_BUTTON, DM_BUTTON_SELECT, DM_BUTTON_PRESSED);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 600, &out) == CP_HMI_QUEUED);
    cp_hmi_written(&s, &p, 8, 610);
    f.input_owner = 0;
    f.queue_result = CP_HMI_QUEUE_SKIP;
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 620, &out) == CP_HMI_FATAL);
    /* Failure completes the batch being written; reset starts neutral. */
    f.queue_result = CP_HMI_QUEUE_OK;
    f.input_owner = 1;
    cp_hmi_reset(&s);
    push(&f, 12, DM_COMMAND_UI, 0, 0);
    assert(cp_hmi_next(&s, &p, &w, queue, &f, 700, &out) == CP_HMI_QUEUED && s.client == 12);
    cp_hmi_fail(&s, &p, WD_ERR_SESSION_CLOSED, 9);
    assert(f.last_error == WD_ERR_SESSION_CLOSED && f.last_client == 12 && !s.client);
    cp_hmi_fail(&s, NULL, WD_ERR_SESSION_CLOSED, 9); /* Absent provider is a no-op. */
    return 0;
}
