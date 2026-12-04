/* Shared audio lane close: literal roles and reasons, independent of the
 * engine's tick. Native focus release follows cp_audio_close_releases. */
#include "../src/carplay_manager/session/audio.h"
#include <assert.h>
#include <string.h>
static unsigned cancels, cancel_role;
static uint64_t cancel_id;
static void cancel(void *context, unsigned role, uint64_t id) {
    assert(context == &cancels);
    ++cancels;
    cancel_role = role;
    cancel_id = id;
}
static void started(struct cp_audio_lane_state *s) {
    memset(s, 0, sizeof(*s));
    s->active = s->configured = s->ready = s->start_sent = s->started = 1;
    s->driver_preparing = s->close_sent = 1;
}
int main(void) {
    const struct cp_audio_focus focus = {.cancel = cancel, .context = &cancels};
    struct cp_audio_lane_state s;
    /* An inactive lane is left alone. */
    memset(&s, 0, sizeof(s));
    s.configured = s.closing = s.close_sent = 1;
    assert(!cp_audio_lane_close(&s, &focus, WAI_PCM_SPEECH, 7, CP_AUDIO_CLOSE_OTHER, 1));
    assert(!cancels && s.closing && s.close_sent);
    /* Started media keeps its grant on TEARDOWN and focus loss. */
    started(&s);
    assert(cp_audio_lane_close(&s, &focus, WAI_PCM_MEDIA, 7, CP_AUDIO_CLOSE_TEARDOWN, 1));
    assert(!cancels && !s.active && !s.started && !s.ready && !s.start_sent &&
           !s.driver_preparing && s.closing && !s.close_sent);
    started(&s);
    assert(cp_audio_lane_close(&s, &focus, WAI_PCM_MEDIA, 7, CP_AUDIO_CLOSE_FOCUS_LOST, 1));
    assert(!cancels);
    /* Media that never started, and any failure, release the grant. */
    started(&s);
    s.started = 0;
    assert(cp_audio_lane_close(&s, &focus, WAI_PCM_MEDIA, 7, CP_AUDIO_CLOSE_TEARDOWN, 1));
    assert(cancels == 1 && cancel_role == WAI_PCM_MEDIA && cancel_id == 7);
    started(&s);
    assert(cp_audio_lane_close(&s, &focus, WAI_PCM_MEDIA, 8, CP_AUDIO_CLOSE_OTHER, 1));
    assert(cancels == 2 && cancel_id == 8);
    /* Other roles always release, by their own role and focus ID. */
    started(&s);
    assert(cp_audio_lane_close(&s, &focus, WAI_PCM_SPEECH, 9, CP_AUDIO_CLOSE_TEARDOWN, 1));
    assert(cancels == 3 && cancel_role == WAI_PCM_SPEECH && cancel_id == 9);
    /* No focus (discarded LPCM): state still closes. Without a running helper
     * nothing waits for CLOSE. */
    started(&s);
    assert(cp_audio_lane_close(&s, NULL, WAI_PCM_TELEPHONY, 9, CP_AUDIO_CLOSE_OTHER, 0));
    assert(cancels == 3 && !s.active && !s.closing && !s.close_sent);
    /* An unconfigured lane has no helper configuration to close. */
    started(&s);
    s.configured = 0;
    assert(cp_audio_lane_close(&s, &focus, WAI_PCM_ANNOUNCEMENT, 10, CP_AUDIO_CLOSE_OTHER, 1));
    assert(cancels == 4 && !s.closing);
    return 0;
}
