#include "dsicarplay_port.h"
#include "dsicarplay_provider.h"
#include "../../common/wireless_audio/audio_ipc.h"
static int dsi_open(const struct cm_dsi_port *p) {
    return !p->open || p->open(p->context);
}
static int focus_begin(void *context, unsigned role, uint64_t id, uint64_t deadline) {
    const struct cm_dsi_port *p = context;
    if (!dsi_open(p) || role > WAI_PCM_SPEECH) {
        return 0;
    }
    return role == WAI_PCM_MEDIA ? dsicarplay_media_begin(p->provider, id, deadline)
           : role == WAI_PCM_SPEECH
               ? dsicarplay_microphone_begin(p->provider, id, deadline)
               : dsicarplay_main_output_begin(p->provider,
                                              role == WAI_PCM_TELEPHONY ? WAI_OUTPUT_TELEPHONY
                                                                        : WAI_OUTPUT_ALERT,
                                              id, deadline);
}
static int focus_prepared(void *context, unsigned role, uint64_t id) {
    const struct cm_dsi_port *p = context;
    if (!dsi_open(p)) {
        return 0;
    }
    return role == WAI_PCM_MEDIA ? dsicarplay_media_prepared(p->provider, id)
                                 : dsicarplay_microphone_prepared(p->provider, id);
}
static int focus_poll(void *context, unsigned role, uint64_t id, uint64_t now) {
    const struct cm_dsi_port *p = context;
    if (!dsi_open(p)) {
        return WD_MEDIA_FAILED;
    }
    return role == WAI_PCM_MEDIA ? dsicarplay_media_poll(p->provider, id, now)
                                 : dsicarplay_microphone_poll(p->provider, id, now);
}
/* Both transports release only their own media stream (user-approved,
 * 2026-11-08); a completed HMI grant is unpublished, not left dangling. */
static void focus_cancel(void *context, unsigned role, uint64_t id) {
    const struct cm_dsi_port *p = context;
    if (role == WAI_PCM_MEDIA) {
        dsicarplay_media_release(p->provider, id);
    } else {
        dsicarplay_audio_release(p->provider, id);
    }
}
static int focus_capture(void *context, uint64_t id) {
    const struct cm_dsi_port *p = context;
    (void)id;
    return dsi_open(p) && dsicarplay_microphone_capture_enabled(p->provider);
}
struct cp_audio_focus cm_dsi_audio_focus(const struct cm_dsi_port *p) {
    return (struct cp_audio_focus){focus_begin,  focus_prepared, focus_poll,
                                   focus_cancel, (void *)p,      focus_capture};
}
void cm_dsi_complete(const struct cm_dsi_port *p, unsigned client, unsigned kind, unsigned events,
                     enum wd_error error, unsigned cseq, int detail) {
    for (unsigned i = 0; i < (events ? events : 1); ++i) {
        dsicarplay_complete_request(p->provider, client, kind, error, cseq, detail);
    }
}
int cm_dsi_media_owner(const struct cm_dsi_port *p, unsigned client) {
    return dsi_open(p) && dsicarplay_media_input_owner(p->provider, client);
}
