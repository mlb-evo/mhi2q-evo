#include "native_session.h"
#include "dsicarplay/dsicarplay_provider.h"
#include <string.h>
static int take(void *context, struct dm_request *request) {
    struct cm_native_session *n = context;
    return n->ready && (!n->admit || n->admit(n->context)) && dsicarplay_take(n->provider, request);
}
static int input_owner(void *context, unsigned client) {
    struct cm_native_session *n = context;
    return n->ready && dsicarplay_input_owner(n->provider, client);
}
static void modes(void *context, const struct dm_state *state) {
    struct cm_native_session *n = context;
    n->modes = *state;
    n->have_modes = 1;
    if (n->ready) {
        dsicarplay_state(n->provider, state);
    }
}
static int text_input(void *context, int state) {
    struct cm_native_session *n = context;
    n->text_input = state;
    n->have_text_input = 1;
    return !n->ready || dsicarplay_text_input(n->provider, state);
}
static void complete(void *context, unsigned client, unsigned kind, unsigned events,
                     enum wd_error error, unsigned cseq, int detail) {
    cm_dsi_complete(&((struct cm_native_session *)context)->dsi, client, kind, events, error, cseq,
                    detail);
}
static int media_owner(void *context, unsigned client) {
    return cm_dsi_media_owner(&((struct cm_native_session *)context)->dsi, client);
}
void cm_native_session_init(struct cm_native_session *n, struct dsicarplay_provider *provider,
                            int (*open)(void *), int (*admit)(void *), void *context) {
    memset(n, 0, sizeof(*n));
    n->provider = provider;
    n->dsi = (struct cm_dsi_port){provider, open, context};
    n->hmi =
        (struct cp_hmi_platform){n, take, input_owner, modes, text_input, complete, media_owner};
    n->focus = cm_dsi_audio_focus(&n->dsi);
    n->admit = admit;
    n->context = context;
}
void cm_native_session_begin(struct cm_native_session *n, uint64_t generation) {
    n->generation = generation;
    n->configured = n->ready = n->started = 0;
    n->have_modes = n->have_text_input = 0;
    n->start_deadline = 0;
    dsicarplay_attempt_begin(n->provider, generation);
}
void cm_native_session_end(struct cm_native_session *n) {
    cm_native_session_publish(n, 0);
    dsicarplay_attempt_end(n->provider);
    n->configured = n->started = n->have_modes = 0;
    n->start_deadline = 0;
}
enum cm_native_start cm_native_session_tick(struct cm_native_session *n, uint64_t now,
                                            int (*valid)(void *, const struct dm_configuration *,
                                                         uint64_t generation),
                                            void *context, struct dm_configuration *config,
                                            uint64_t *generation, enum wd_error *error) {
    if (dsicarplay_start_failure(n->provider, n->generation, error)) {
        return CM_NATIVE_FAILED;
    }
    if (n->configured && !n->started && n->start_deadline && now >= n->start_deadline) {
        dsicarplay_abort_start(n->provider, n->generation, WD_ERR_START_TIMEOUT);
        *error = WD_ERR_START_TIMEOUT;
        return CM_NATIVE_FAILED;
    }
    if (!dsicarplay_configuration_get(n->provider, config, generation)) {
        return CM_NATIVE_WAITING;
    }
    if (n->configured) {
        return CM_NATIVE_UPDATED;
    }
    if (!valid(context, config, *generation)) {
        dsicarplay_abort_start(n->provider, n->generation, WD_ERR_CONFIGURATION);
        *error = WD_ERR_CONFIGURATION;
        return CM_NATIVE_FAILED;
    }
    n->configured = 1;
    n->start_deadline = now + CP_SERVICE_START_TIMEOUT_MS;
    return CM_NATIVE_CONFIGURED;
}
void cm_native_session_publish(struct cm_native_session *n, int ready) {
    unsigned was = n->ready;
    n->ready = ready != 0;
    dsicarplay_session(n->provider, ready);
    if (n->ready && !was && n->have_modes) {
        dsicarplay_state(n->provider, &n->modes);
    }
    if (n->ready && !was && n->have_text_input) {
        (void)dsicarplay_text_input(n->provider, n->text_input);
    }
    if (!n->ready && was) {
        n->have_text_input = 0;
    }
}
void cm_native_session_started(struct cm_native_session *n) {
    n->started = 1;
    n->start_deadline = 0;
}
