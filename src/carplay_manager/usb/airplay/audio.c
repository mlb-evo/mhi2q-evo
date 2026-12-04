#include "audio.h"
#include "../../../common/async_log.h"
#include "../../profile/audio_focus.h"
#include "ports.h"
#include "../../../../third_party/monocypher/monocypher.h"
#include <string.h>
static enum cp_audio_flow audio_configure(void *context, unsigned i, struct cp_audio_packet *packet,
                                          uint64_t now) {
    struct usb_airplay_audio *a = context;
    const struct cp_audio_lane *l = &a->lane[i];
    if (l->type == RX_STREAM_MAIN_BUFFERED_AUDIO) {
        struct cp_ip_address bind, peer;
        (void)now;
        if (!cp_ip_decode(&bind, a->bind[i]) || !cp_ip_decode(&peer, a->peer[i])) {
            (void)cp_audio_close(&a->engine, i, CP_AUDIO_CLOSE_OTHER, "buffered_address");
            return CP_AUDIO_SKIP_LANE;
        }
        /* The key stays on the lane until cp_audio_close wipes it: a send
         * deferred by IPC backpressure calls configure again. */
        cp_buffered_configure(l, &bind, &peer, packet);
        return CP_AUDIO_ADVANCE;
    }
    struct wai_pcm_configuration config = {
        l->format,         {0}, {0}, l->data_port, l->control_port, l->role, l->peer_data_port,
        (uint32_t)l->type, 0};
    (void)now;
    memcpy(config.bind, a->bind[i], sizeof(config.bind));
    memcpy(config.peer, a->peer[i], sizeof(config.peer));
    packet->op = WAI_CONFIGURE_PCM;
    packet->size = WAI_PCM_CONFIG_BYTES;
    memcpy(packet->payload, &config, packet->size);
    return CP_AUDIO_ADVANCE;
}
static int audio_control_reply(void *context, const struct wai_message *m) {
    return cp_buffered_ack(&((struct usb_airplay_audio *)context)->buffered, m);
}
static const struct cp_audio_policy audio_policy = {.configure = audio_configure,
                                                    .control_reply = audio_control_reply};
void usb_airplay_audio_init(struct usb_airplay_audio *a) {
    memset(a, 0, sizeof(*a));
    a->helper.fd = -1;
    a->helper_path = WIRED_AUDIO_HELPER;
    a->engine =
        (struct cp_audio_engine){&a->helper,        &a->helper_path, &a->next_generation, a->lane,
                                 WIRED_AUDIO_COUNT, &a->focus,       &audio_policy,       a};
}
int usb_airplay_audio_instance(struct usb_airplay_audio *a, unsigned i, uint64_t type,
                               enum ap_setup_role audio_type, uint64_t id,
                               unsigned connection_id_present, uint64_t format, unsigned role,
                               unsigned peer_port, const struct cp_ip_address *local,
                               const struct cp_ip_address *peer, uint64_t now) {
    if (i >= WIRED_AUDIO_COUNT || !a->focus.begin || !a->focus.prepared || !a->focus.poll ||
        !a->focus.cancel || !local || !peer || !cp_ip_valid(local, 0) || !cp_ip_valid(peer, 0) ||
        local->version != peer->version ||
        !wai_pcm_geometry_valid((unsigned)type, format, role, peer_port) ||
        (peer_port && role == WAI_PCM_SPEECH && !a->focus.capture_enabled)) {
        return 0;
    }
    /* The service owns binding. READY proves both real sockets before native
     * publication; a pending CLOSE finishes before reusing this fixed tuple. */
    const struct cp_audio_lane request = {.type = type,
                                          .audio_type = audio_type,
                                          .id = id,
                                          .format = format,
                                          .role = role,
                                          .focus_required = 1,
                                          .capture = peer_port && role == WAI_PCM_SPEECH,
                                          .input = peer_port != 0,
                                          .connection_id_present = connection_id_present,
                                          .data_port = wai_data_port(i),
                                          .control_port = wai_control_port(i),
                                          .peer_data_port = peer_port};
    cp_ip_encode(a->bind[i], local);
    cp_ip_encode(a->peer[i], peer);
    return cp_audio_open(&a->engine, i, &request, now);
}
int usb_airplay_audio_prepare(struct usb_airplay_audio *a, unsigned i, uint64_t id,
                              unsigned present, uint64_t format, unsigned role, unsigned peer_port,
                              const struct cp_ip_address *local, const struct cp_ip_address *peer,
                              uint64_t now) {
    return usb_airplay_audio_instance(
        a, i, i == WIRED_AUDIO_MAIN ? RX_STREAM_MAIN_AUDIO : RX_STREAM_ALT_AUDIO,
        AP_SETUP_ROLE_DEFAULT, id, present, format, role, peer_port, local, peer, now);
}
int usb_airplay_audio_buffered(struct usb_airplay_audio *a, const struct ap_setup_descriptor *d,
                               uint64_t id, const struct cp_ip_address *local,
                               const struct cp_ip_address *peer, uint64_t now) {
    struct cp_audio_lane request;
    if (!a->focus.begin || !a->focus.prepared || !a->focus.poll || !a->focus.cancel || !local ||
        !peer || !cp_ip_valid(local, 0) || !cp_ip_valid(peer, 0) ||
        local->version != peer->version) {
        return 0;
    }
    cp_buffered_lane(&request, d, id, CP_WIRED_AUDIO_BUFFERED_DATA_PORT);
    cp_ip_encode(a->bind[WIRED_AUDIO_MEDIA], local);
    cp_ip_encode(a->peer[WIRED_AUDIO_MEDIA], peer);
    int opened = cp_audio_open(&a->engine, WIRED_AUDIO_MEDIA, &request, now);
    crypto_wipe(&request, sizeof(request));
    if (opened) {
        cp_buffered_reset(&a->buffered);
    }
    return opened;
}
int usb_airplay_audio_tick(struct usb_airplay_audio *a, uint64_t now) {
    cp_audio_tick(&a->engine, now);
    return 1;
}
void usb_airplay_audio_stop(struct usb_airplay_audio *a, uint64_t now) {
    for (unsigned i = 0; i < WIRED_AUDIO_COUNT; ++i) {
        (void)cp_audio_close(&a->engine, i, CP_AUDIO_CLOSE_OTHER, "session_end");
    }
    cp_buffered_reset(&a->buffered);
    wai_helper_stop(&a->helper, now);
}
int usb_airplay_audio_reap(struct usb_airplay_audio *a, uint64_t now) {
    (void)wai_helper_poll(&a->helper, now);
    return !a->helper.pid;
}
