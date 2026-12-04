#ifndef CARPLAY_HMI_PLATFORM_H
#define CARPLAY_HMI_PLATFORM_H
#include "modes.h"
#include "platform.h"
/* Synchronous transport-neutral HMI operations. Adapter owns readiness/admission
 * policy; take copies one request, input_owner validates the current client,
 * modes publishes parsed phone state, text_input accepts a validated input mode,
 * complete reports one wd_error result for every native request of a batch and
 * media_owner validates media-button ownership. Both transports use the same
 * DSI-backed complete/media_owner (dsicarplay_port.h). */
struct cp_hmi_platform {
    void *context;
    int (*take)(void *, struct dm_request *);
    int (*input_owner)(void *, unsigned client);
    void (*modes)(void *, const struct dm_state *);
    int (*text_input)(void *, int state);
    void (*complete)(void *, unsigned client, unsigned kind, unsigned events, enum wd_error,
                     unsigned cseq, int detail);
    int (*media_owner)(void *, unsigned client);
};
#endif
