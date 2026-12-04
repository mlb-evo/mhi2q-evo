#ifndef BT_CONNECTION_PROGRESS_H
#define BT_CONNECTION_PROGRESS_H
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../common/async_log.h"
enum {
    BT_CONNECTION_REJECT_TAG_CAPACITY = 32,
    BT_PROGRESS_HEARTBEAT_MS = 5000,
    BT_PROGRESS_REJECT_DECIMAL_BYTES = sizeof("4294967295") - 1
};
struct bt_connection_snapshot {
    unsigned attempted, connected, closed, detected, syn, ack, mfi, identified, failure, stop,
        fault;
    unsigned waiting, reply, backend, authorized, subscriptions, wifi, starts, stops, packets;
    unsigned carplay_seen, carplay_available, wireless_seen, wireless_available, info_bt_match;
    int open_rc, backend_errno;
    unsigned marker_sent, marker_done;
    int marker_rc;
    uint64_t rx_events, rx_bytes;
    unsigned reject_count, reject_invalid, reject_tags[BT_CONNECTION_REJECT_TAG_CAPACITY];
};
struct bt_connection_progress {
    struct bt_connection_snapshot previous;
    uint64_t at;
    unsigned valid, busy;
};
static const char *bt_connection_progress_reason(const struct bt_connection_snapshot *s) {
    if (s->closed) {
        return "closed";
    }
    if (s->failure || s->stop || s->fault) {
        return "failure_closing";
    }
    if (!s->attempted) {
        return "rfcomm_submission";
    }
    if (!s->connected) {
        return "rfcomm_open";
    }
    if (!s->detected || !s->syn || !s->ack) {
        return "iap2_link";
    }
    if (s->backend) {
        return "mfi_helper";
    }
    if (s->waiting) {
        return "peer_ack";
    }
    if (!s->mfi) {
        return "mfi_exchange";
    }
    if (!s->identified) {
        return "identification_reply";
    }
    if (!s->authorized) {
        return "receiver_authorization";
    }
    if (!s->wifi) {
        return "phone_wifi_request";
    }
    if (!s->starts) {
        return "phone_start_request";
    }
    return "network_handoff_or_deadline";
}
/* Called by the worker only, after releasing the SDK mutex. No packet bodies. */
static void bt_connection_progress_emit(struct bt_connection_progress *r,
                                        const struct bt_connection_snapshot *s, uint64_t ms) {
    char rejects[BT_CONNECTION_REJECT_TAG_CAPACITY * (BT_PROGRESS_REJECT_DECIMAL_BYTES + 1) + 1];
    size_t used = 0;
    unsigned i;
    if (r->valid && !r->busy && !memcmp(&r->previous, s, sizeof(*s)) &&
        ms - r->at < BT_PROGRESS_HEARTBEAT_MS) {
        return;
    }
    memcpy(rejects, "-", sizeof("-"));
    for (i = 0; i < s->reject_count && i < BT_CONNECTION_REJECT_TAG_CAPACITY; ++i) {
        int n = snprintf(rejects + used, sizeof(rejects) - used, "%s%u", i ? "," : "",
                         s->reject_tags[i]);
        if (n < 0 || (size_t)n >= sizeof(rejects) - used) {
            break;
        }
        used += (size_t)n;
    }
    /* One queue record: no stdio sink, payload or interleaved fragments. */
    cp_log_printf(
        "progress v=1 ms=%llu wait=%s attempted=%u open_rc=%d connected=%u closed=%u "
        "detected=%u syn=%u ack=%u mfi=%u identified=%u failure=%u stop=%u fault=%u "
        "waiting_ack=%u backend=%u backend_errno=%d authorized=%u subscriptions=%u wifi=%u "
        "starts=%u stops=%u packets=%u reject_invalid=%u rejects=%s "
        "carplay_seen=%u carplay_available=%u wireless_seen=%u wireless_available=%u "
        "info_bt_match=%u marker_sent=%u marker_done=%u marker_rc=%d rx_events=%llu "
        "rx_bytes=%llu\n",
        (unsigned long long)ms, bt_connection_progress_reason(s), s->attempted, s->open_rc,
        s->connected, s->closed, s->detected, s->syn, s->ack, s->mfi, s->identified, s->failure,
        s->stop, s->fault, s->waiting, s->backend, s->backend_errno, s->authorized,
        s->subscriptions, s->wifi, s->starts, s->stops, s->packets, s->reject_invalid, rejects,
        s->carplay_seen, s->carplay_available, s->wireless_seen, s->wireless_available,
        s->info_bt_match, s->marker_sent, s->marker_done, s->marker_rc,
        (unsigned long long)s->rx_events, (unsigned long long)s->rx_bytes);
    r->previous = *s;
    r->at = ms;
    r->valid = 1;
    r->busy = 0;
}
static void bt_connection_progress_busy(struct bt_connection_progress *r, uint64_t ms) {
    if (r->busy && ms - r->at < BT_PROGRESS_HEARTBEAT_MS) {
        return;
    }
    cp_log_printf("progress v=1 ms=%llu wait=sdk_mutex_busy\n", (unsigned long long)ms);
    r->at = ms;
    r->busy = 1;
}
#endif
