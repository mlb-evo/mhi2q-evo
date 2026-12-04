/* Real receiver handlers against a platform with no native provider. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
/* Receiver handlers without a native provider (a supported research path)
 * and the shared audio close rule. */
struct fake_focus {
    unsigned cancelled;
};
static void fake_cancel(void *context, unsigned role, uint64_t id) {
    struct fake_focus *f = context;
    assert(role == WAI_PCM_MEDIA && id == 29);
    ++f->cancelled;
}
int main(void) {
    struct receiver *r = calloc(1, sizeof(*r));
    struct fake_focus f = {0};
    struct iap2_now_playing_state playing = {0};
    struct iap2_phone_state phone = {0};
    assert(r && !cp_log_start(STDOUT_FILENO, "platform-test"));
    /* Absent provider: no HMI work, no failure, no publication. */
    assert(wlan_hmi_tick(r, 1) && !r->terminate);
    wlan_hmi_close(r);
    /* Phone state needs a provider and an authenticated, open session. */
    r->core.lifetime.phase = CP_PHASE_AUTHENTICATED;
    assert(!receive_now_playing_state(r, 31, &playing));
    assert(!receive_phone_state(r, 31, &phone, IAP2_PHONE_CALLS));
    struct cp_audio_lane *a = &r->audio[RX_AUDIO_MEDIA];
    r->focus = (struct cp_audio_focus){.context = &f, .cancel = fake_cancel};
    a->focus_required = 1;
    a->role = WAI_PCM_MEDIA;
    a->type = RX_STREAM_MAIN_HIGH_AUDIO;
    a->id = a->focus_id = 29;
    a->state.active = a->state.started = 1;
    wireless_audio_close(r, RX_AUDIO_MEDIA, CP_AUDIO_CLOSE_TEARDOWN, "stream_teardown");
    assert(!f.cancelled);
    a->state.active = 1;
    wireless_audio_close(r, RX_AUDIO_MEDIA, CP_AUDIO_CLOSE_FOCUS_LOST, "audio_focus_lost");
    assert(!f.cancelled);
    a->state.active = 1;
    wireless_audio_close(r, RX_AUDIO_MEDIA, CP_AUDIO_CLOSE_OTHER, "helper_failed");
    assert(f.cancelled == 1);
    free(r);
    cp_log_stop();
    return 0;
}
