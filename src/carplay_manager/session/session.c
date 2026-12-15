#include "session.h"
#include <string.h>
static void screens_detached(struct cp_session *s) {
    memset(s->screen, 0, sizeof(s->screen));
    for (unsigned i = 0; i < CP_VIDEO_SCREENS; ++i) {
        s->screen[i].owner = -1;
    }
}
void cp_session_init(struct cp_session *s) {
    memset(s, 0, sizeof(*s));
    screens_detached(s);
    cp_video_closer_init(&s->closer);
}
void cp_session_release(struct cp_session *s, enum cp_phase_event event) {
    cp_setup_pending_clear(&s->setup);
    memset(&s->setup, 0, sizeof(s->setup));
    cp_stream_ids_clear(&s->ids);
    cp_playback_reset(&s->playback);
    memset(&s->settings, 0, sizeof(s->settings));
    cp_record_reset(&s->record);
    memset(&s->events, 0, sizeof(s->events));
    cp_hmi_reset(&s->hmi);
    screens_detached(s);
    memset(&s->demand, 0, sizeof(s->demand));
    s->view_areas = 0;
    cp_profile_thaw(&s->profile);
    (void)cp_phase_advance(&s->lifetime.phase, event);
    s->lifetime.deadline = 0;
}
