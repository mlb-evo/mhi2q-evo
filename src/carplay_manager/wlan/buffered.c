#include "receiver_internal.h"
#include "media.h"
#include "ports.h"
#include "../profile/info.h"
#include "../session/buffered_setup.h"
#include "../session/buffered.h"
#include "../../common/async_log.h"
#include "../../../third_party/monocypher/monocypher.h"
#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
static int reply(struct receiver *r, const struct ap_http_request *q, unsigned status,
                 const unsigned char *p, size_t n) {
    return cp_channel_reply(&r->control, q, status, n ? "application/x-apple-binary-plist" : NULL,
                            p, n);
}
int wireless_buffered_setup(struct receiver *r, const struct ap_setup_descriptor *d,
                            struct setup_stream *stream) {
    struct cp_audio_lane *lane = &r->audio[RX_AUDIO_MEDIA];
    struct cp_audio_lane request;
    if (!cp_buffered_setup_profile_matches(d, r->main_buffered)) {
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    /* A live realtime media stream is handed over (cp_audio_open). */
    if ((lane->state.active && lane->type != RX_STREAM_MAIN_BUFFERED_AUDIO &&
         !cp_audio_media_lane(lane)) ||
        r->audio_service.stopping || r->buffered.pending) {
        return AP_HTTP_RESPONSE_INVALID_STATE;
    }
    int status = cp_buffered_stream_id(&r->core.ids, d, r->audio_generation + 1, &stream->id);
    if (status != AP_HTTP_RESPONSE_OK) {
        cp_log_printf("buffered_setup rejected=stream_id status=%d\n", status);
        return status;
    }
    stream->connection_id_present = d->id.present;
    stream->format = d->format.value;
    unsigned data_port = 0, control_port = 0;
    if (!cp_audio_inherited_ports(lane, RX_STREAM_MAIN_BUFFERED_AUDIO, &data_port, &control_port)) {
        int fd = receiver_listen_on(r, &data_port, 0, WCP_BIND_PORT(WCP_AUDIO103_DATA_PORT));
        if (fd < 0) {
            cp_log_printf("buffered_setup rejected=data_port_bind errno=%d\n", errno);
            return AP_HTTP_RESPONSE_UNAVAILABLE;
        }
        close(fd);
    }
    cp_buffered_lane(&request, d, stream->id, data_port);
    const struct cp_audio_engine engine = wireless_audio_engine(r);
    int opened = cp_audio_open(&engine, RX_AUDIO_MEDIA, &request, airplay_clock_now_ms());
    crypto_wipe(&request, sizeof(request));
    if (!opened) {
        cp_log_puts("buffered_setup rejected=lane_open");
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    cp_buffered_reset(&r->buffered);
    stream->data_port = lane->data_port;
    stream->audio_buffer_bytes = BAP_BUFFER_BYTES;
    stream->audio_lane_present = 1;
    stream->audio_lane = RX_AUDIO_MEDIA;
    cp_log_printf("buffered_setup accepted=aac_lc_48000_stereo packet_format=%s data_port=%u "
                  "stream_id_present=%u\n",
                  d->apap.value ? "apap" : "rtp", lane->data_port, d->id.present);
    return RX_AUDIO_SETUP_PENDING;
}
static int answer(struct receiver *r) {
    return reply(r, &r->buffered_request, r->buffered.status, r->buffered.reply,
                 r->buffered.reply_bytes);
}
int wireless_buffered_request(struct receiver *r, const struct ap_http_request *q,
                              const unsigned char *body) {
    enum cp_buffered_result rc = cp_buffered_request(
        &r->buffered, &r->audio[RX_AUDIO_MEDIA], r->control.encrypted && r->main_buffered,
        &r->feedback_clock, &r->writer, q, body, airplay_clock_now_ms());
    switch (rc) {
    case CP_BUFFERED_NONE:
        return -1;
    case CP_BUFFERED_REPLY:
        return reply(r, q, r->buffered.status, r->buffered.reply, r->buffered.reply_bytes);
    case CP_BUFFERED_PENDING:
        r->buffered_request = *q;
        return 1;
    default:
        return 0;
    }
}
int wireless_buffered_reply(void *context, const struct wai_message *m) {
    struct receiver *r = context;
    return cp_buffered_ack(&r->buffered, m);
}
int wireless_buffered_tick(struct receiver *r) {
    const struct cp_audio_engine engine = wireless_audio_engine(r);
    switch (cp_buffered_poll(&r->buffered, &engine, RX_AUDIO_MEDIA, airplay_clock_now_ms())) {
    case CP_BUFFERED_REPLY:
        if (!answer(r)) {
            r->terminate = 1;
            return 0;
        }
        return 1;
    case CP_BUFFERED_FAIL:
        return 0;
    default:
        return 1;
    }
}

int wireless_buffered_info(struct receiver *r) {
    struct bp_view view;
    unsigned obj;
    const unsigned char *mac;
    size_t n, size;
    char saved_mac[17];
    if (!bp_open(&view, r->info, r->info_n) ||
        !bp_dict(&view, view.root, WI_FIELD_MAC_ADDRESS, &obj) ||
        !bp_bytes(&view, obj, BP_ASCII_STRING, &mac, &n) || n != sizeof(saved_mac)) {
        return 0;
    }
    memcpy(saved_mac, mac, n);
    if (!carplay_info_build_session(&r->writer, CARPLAY_INFO_WIRELESS, r->device_id,
                                    r->info_bluetooth_id, r->info_cluster, &r->info_configuration,
                                    r->main_buffered, receiver_playback_allowed(r), &size) ||
        !bp_open(&view, r->writer.bytes, size) ||
        !bp_dict(&view, view.root, WI_FIELD_MAC_ADDRESS, &obj) ||
        !bp_bytes(&view, obj, BP_ASCII_STRING, &mac, &n) || n != sizeof(saved_mac)) {
        return 0;
    }
    memcpy(r->writer.bytes + (mac - view.p), saved_mac, n);
    memcpy(r->info, r->writer.bytes, size);
    r->info_n = size;
    return 1;
}
