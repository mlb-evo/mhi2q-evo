#ifndef DSICARPLAY_PORT_H
#define DSICARPLAY_PORT_H
#include "../profile/audio_focus.h"
#include "../profile/platform.h"
struct dsicarplay_provider;
/* One DSI-provider-backed HMI/audio-focus port for USB and WLAN.
 * open (optional) closes the port while the transport is not ready: USB
 * passes "native session ready and manager epoch current"; WLAN passes NULL.
 * While closed, focus begin/prepared/poll/capture and media ownership fail.
 * Cancel always runs so a closing lane releases its own media stream.
 * The port must outlive every cp_audio_focus copy that points at it. */
struct cm_dsi_port {
    struct dsicarplay_provider *provider;
    int (*open)(void *);
    void *context;
};
struct cp_audio_focus cm_dsi_audio_focus(const struct cm_dsi_port *);
/* One transport result completes every original native request of a batch. */
void cm_dsi_complete(const struct cm_dsi_port *, unsigned client, unsigned kind, unsigned events,
                     enum wd_error, unsigned cseq, int detail);
int cm_dsi_media_owner(const struct cm_dsi_port *, unsigned client);
#endif
