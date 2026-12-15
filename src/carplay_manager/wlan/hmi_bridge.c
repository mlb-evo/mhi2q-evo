#define _POSIX_C_SOURCE 200809L
#include "../session/command.h"
#include "../session/engine.h"
#include "hmi_bridge.h"
#include "media.h"
#include "event.h"
#include "../airplay/clock.h"
#include "../profile/commands.h"
#include "../profile/info.h"
#include "../input/knob_protocol.h"
#include "../input/playback_protocol.h"
#include "../../common/async_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
/* Internal queue bound, independent of the AirPlay record wire limit. */
#define MODE_QUEUE_RESERVE_BYTES 1024u
static const struct cp_hmi_platform *hmi_port(const struct receiver *r) {
    return r->provider ? &r->native.hmi : NULL;
}
static int ready(const struct receiver *r) {
    return cp_phase_authenticated(r->core.lifetime.phase) && r->core.record.accepted &&
           r->event.fd >= 0 && r->event.encrypted && !cp_session_closing(&r->core.lifetime);
}
void wlan_hmi_close(struct receiver *r) {
    /* A write timeout already completed its batch; close must not reply twice. */
    if (r->core.events.transaction[CP_EVENT_COMMAND].pending &&
        r->core.events.transaction[CP_EVENT_COMMAND].deadline) {
        cp_hmi_fail(&r->core.hmi, hmi_port(r), WD_ERR_SESSION_CLOSED,
                    r->core.events.transaction[CP_EVENT_COMMAND].pending);
    }
    cp_hmi_reset(&r->core.hmi);
    r->core.events.transaction[CP_EVENT_COMMAND].pending = 0;
    r->core.events.transaction[CP_EVENT_COMMAND].deadline =
        r->core.events.transaction[CP_EVENT_COMMAND].write_end = 0;
    r->input_received_ns = r->input_queued_ns = 0;
    if (r->provider) {
        dsicarplay_phone_end(r->provider);
        cm_native_session_publish(&r->native, 0);
    }
}
static int event_video_ready(void *context) {
    return ((const struct receiver *)context)->event.fd >= 0;
}
static int event_permission_ready(void *context) {
    struct receiver *r = context;
    return r->event.fd >= 0 && r->event.encrypted &&
           cp_phase_authenticated(r->core.lifetime.phase) &&
           !cp_session_closing(&r->core.lifetime) &&
           CP_CHANNEL_TX_BYTES - cp_channel_pending(&r->event) >=
               BP_MAX_BYTES + MODE_QUEUE_RESERVE_BYTES;
}
/* Screen UUIDs come from the /info displays the phone received. */
static const char *event_screen_uuid(void *context, unsigned screen) {
    struct receiver *r = context;
    char *uuid = screen == RX_SCREEN_MAIN ? r->main_uuid : r->cluster_uuid;
    return wireless_video_screen_uuid(r, screen, uuid) ? uuid : NULL;
}
static void event_screen_failed(void *context, unsigned screen) {
    wireless_video_lane_close(context, screen, "command_failed");
}
/* Wait for output space before removing an admitted request. */
static int event_command_ready(void *context) {
    struct receiver *r = context;
    const struct cp_event_transaction *t = r->core.events.transaction;
    unsigned wait_reasons = (!ready(r) ? WD_INPUT_WAIT_NOT_READY : 0) |
                            (t[CP_EVENT_COMMAND].pending ? WD_INPUT_WAIT_MODE : 0) |
                            (t[CP_EVENT_TUNNEL].pending ? WD_INPUT_WAIT_IAP : 0) |
                            (t[CP_EVENT_VIDEO].pending ? WD_INPUT_WAIT_VIDEO : 0);
    if (CP_CHANNEL_TX_BYTES - (r->event.tx_n - r->event.tx_at) <
        BP_MAX_BYTES + MODE_QUEUE_RESERVE_BYTES) {
        wait_reasons |= WD_INPUT_WAIT_SPACE;
    }
    if (wait_reasons) {
        dsicarplay_note_input_wait(r->provider, wait_reasons, t[CP_EVENT_COMMAND].pending,
                                   t[CP_EVENT_TUNNEL].pending, t[CP_EVENT_VIDEO].pending);
        return 0;
    }
    return 1;
}
static void event_command_queued(void *context, const struct dm_request *request, unsigned seq) {
    struct receiver *r = context;
    int input = !r->core.hmi.media &&
                (request->kind == DM_COMMAND_BUTTON || request->kind == DM_COMMAND_ROTARY);
    r->input_send_ns = 0;
    r->input_send_calls = r->input_send_eagain = 0;
    r->input_received_ns = input ? request->input_received_ns : 0;
    r->input_queued_ns = r->input_received_ns ? airplay_clock_now_ns() : 0;
    if (r->input_received_ns && r->input_queued_ns >= r->input_received_ns) {
        cp_log_printf(
            "dsicarplay=input_latency stage=queued rpc=%s cseq=%u client=%u "
            "queue_depth=%u queue_ns=%llu received_ns=%llu queued_ns=%llu "
            "wake_ns=%llu wait_samples=%u wait_not_ready=%u wait_mode=%u wait_iap=%u "
            "wait_video=%u wait_space=%u mode_cseq=%u iap_cseq=%u video_cseq=%u\n",
            dm_command_name(request->kind), seq, request->client, request->input_queue_depth,
            (unsigned long long)(r->input_queued_ns - r->input_received_ns),
            (unsigned long long)r->input_received_ns, (unsigned long long)r->input_queued_ns,
            (unsigned long long)request->input_wake_ns, request->input_wait_samples,
            !!(request->input_wait_reasons & WD_INPUT_WAIT_NOT_READY),
            !!(request->input_wait_reasons & WD_INPUT_WAIT_MODE),
            !!(request->input_wait_reasons & WD_INPUT_WAIT_IAP),
            !!(request->input_wait_reasons & WD_INPUT_WAIT_VIDEO),
            !!(request->input_wait_reasons & WD_INPUT_WAIT_SPACE), request->input_wait_mode_cseq,
            request->input_wait_iap_cseq, request->input_wait_video_cseq);
    }
}
struct cp_event_port wlan_event_port(struct receiver *r) {
    return (struct cp_event_port){.context = r,
                                  .emit = receiver_event_emit,
                                  .writer = &r->writer,
                                  .hmi = hmi_port(r),
                                  .video_ready = event_video_ready,
                                  .permission_ready = event_permission_ready,
                                  .screen_uuid = event_screen_uuid,
                                  .screen_failed = event_screen_failed,
                                  .command_ready = event_command_ready,
                                  .command_queued = event_command_queued};
}
int wlan_hmi_tick(struct receiver *r, uint64_t now_ms) {
    if (!r->provider) {
        return 1;
    }
    if (dsicarplay_failed(r->provider)) {
        r->terminate = 1;
        return 0;
    }
    cm_native_session_publish(&r->native, ready(r));
    if (dsicarplay_input_failed(r->provider)) {
        cp_log_puts("dsicarplay=input_failed reason=release_not_deliverable action=close_session");
        return 0;
    }
    const struct cp_event_port port = wlan_event_port(r);
    return cp_session_command_step(&r->core, &port, now_ms);
}
void wlan_hmi_written(struct receiver *r) {
    if (!r->core.events.transaction[CP_EVENT_COMMAND].pending) {
        return;
    }
    uint64_t written_ns = airplay_clock_now_ns();
    if (r->input_received_ns && r->input_queued_ns >= r->input_received_ns &&
        written_ns >= r->input_queued_ns) {
        cp_log_printf(
            "dsicarplay=input_latency stage=written rpc=%s cseq=%u client=%u "
            "queue_ns=%llu write_ns=%llu total_ns=%llu written_ns=%llu "
            "send_calls=%u send_eagain=%u send_ns=%llu policy=socket_write\n",
            dm_command_name(r->core.hmi.kind), r->core.events.transaction[CP_EVENT_COMMAND].pending,
            r->core.hmi.client, (unsigned long long)(r->input_queued_ns - r->input_received_ns),
            (unsigned long long)(written_ns - r->input_queued_ns),
            (unsigned long long)(written_ns - r->input_received_ns), (unsigned long long)written_ns,
            r->input_send_calls, r->input_send_eagain, (unsigned long long)r->input_send_ns);
    }
    cp_session_command_written(&r->core, hmi_port(r), airplay_clock_now_ms());
    r->input_received_ns = r->input_queued_ns = 0;
}
int wlan_hmi_info(struct receiver *r) {
    struct dm_configuration config;
    uint64_t generation;
    if (!r->provider || !dsicarplay_active(r->provider)) {
        cp_log_puts("dsicarplay=profile_unavailable reason=provider_inactive");
        return 0;
    }
    if (!dsicarplay_configuration_get(r->provider, &config, &generation)) {
        cp_log_puts("dsicarplay=profile_unavailable reason=configuration_missing");
        return 0;
    }
    if (cp_profile_offer(&r->core.profile, generation) != CP_PROFILE_APPLY) {
        return 1;
    }
    struct bp_view old;
    unsigned object;
    const unsigned char *mac;
    size_t length, size;
    char saved_mac[WI_MAC_TEXT_BYTES];
    if (!bp_open(&old, r->info, r->info_n) ||
        !bp_dict(&old, old.root, WI_FIELD_MAC_ADDRESS, &object) ||
        !bp_bytes(&old, object, BP_ASCII_STRING, &mac, &length) || length != sizeof(saved_mac)) {
        return 0;
    }
    memcpy(saved_mac, mac, sizeof(saved_mac));
    if (!carplay_info_build_session(&r->writer, CARPLAY_INFO_WIRELESS, r->device_id,
                                    r->info_bluetooth_id, r->info_cluster, &config,
                                    r->main_buffered, receiver_playback_allowed(r), &size)) {
        cp_log_printf(
            "dsicarplay=profile_unavailable reason=configuration_incompatible generation=%llu\n",
            (unsigned long long)generation);
        return 0;
    }
    struct bp_view updated;
    if (!bp_open(&updated, r->writer.bytes, size) ||
        !bp_dict(&updated, updated.root, WI_FIELD_MAC_ADDRESS, &object) ||
        !bp_bytes(&updated, object, BP_ASCII_STRING, &mac, &length) ||
        length != sizeof(saved_mac)) {
        return 0;
    }
    memcpy(r->writer.bytes + (mac - updated.p), saved_mac, sizeof(saved_mac));
    memcpy(r->info, r->writer.bytes, size);
    r->info_n = size;
    r->info_configuration = config;
    cp_profile_applied(&r->core.profile, generation);
    return 1;
}
