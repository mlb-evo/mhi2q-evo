/* P5092 only: fresh SDP callback -> outbound DLC -> bounded iAP2 handshake.
 * All storage lasts for the process; no registration/unregistration of services.
 * State and traces are serialized by the already validated recursive SDK mutex. */
#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "bt_diagnostics.h"
#include "bt_phone_lifecycle.h"
#include "bt_wifi_config.h"
#include <stdlib.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
struct iap2_bt_link;
static void bt_wireless_runtime_message(struct iap2_bt_link *, unsigned, const unsigned char *,
                                        unsigned);
#include "../common/iap2/iap2_bt_link.h"
#ifndef RF_OPEN
#define RF_OPEN                                                                                    \
    ((unsigned char (*)(void *, unsigned char, void *, unsigned char))(uintptr_t)0x277644)
#define RF_SEND ((unsigned char (*)(void *, void *))(uintptr_t)0x277378)
#define RF_CLOSE ((unsigned char (*)(void *))(uintptr_t)0x277578)
#define RF_CREDIT ((unsigned char (*)(void *, unsigned char))(uintptr_t)0x2772dc)
#define RF_OWNED ((int (*)(void *))(uintptr_t)0x2027c0)
#endif
#define RF_TX_TRACE 1000
#define RF_RC_TRACE 2000
#define RF_TRACE_MAX 768
#define RF_TRACE_BYTES 49152
enum {
    RF_CONTROL_FIRST_SLOT = 3,
    RF_SDK_SEND_PENDING = 2,
    RF_MARKER_HEARTBEAT_MS = 5000,
    RF_MARKER_STATUS_UNAVAILABLE = -1
};
#include "bt_remote_name.h"
#include "bt_rfcomm_abi.h"
struct rf_native_generation {
    uint32_t channel[RF_NATIVE_CHANNEL_BYTES / sizeof(uint32_t)];
    uint32_t packets[IAP2_BT_LINK_TX][RF_NATIVE_PACKET_BYTES / sizeof(uint32_t)];
    struct iap2_bt_link link;
    struct brn_request name;
    struct rf_native_generation *next;
};
static struct rf_native_generation rf_initial, *rf_native = &rf_initial, *rf_retained;
static unsigned rf_generation_count;
static uint64_t rf_generation;
int bt_cm_session_current(void);
#define rf_channel (rf_native->channel)
#define rf_packets (rf_native->packets)
#define rf_link (rf_native->link)
static pthread_mutex_t *rf_mutex;
static int rf_memory_fd = -1;
static unsigned rf_gate, rf_attempted, rf_channel_number, rf_connected, rf_closed;
static unsigned rf_expired, rf_close_called, rf_credits, rf_fault, rf_sent[IAP2_BT_LINK_TX],
    rf_done[IAP2_BT_LINK_TX];
static volatile unsigned rf_abort;
static int rf_open_rc = -1, rf_close_rc = -1, rf_send_rc[IAP2_BT_LINK_TX], rf_credit_rc = -1;
static uint64_t rf_start, rf_opened_at, rf_deadline;
static uint64_t rf_rx_events, rf_rx_bytes;
static uint64_t rf_marker_submitted_at, rf_marker_diag_at, rf_last_callback_at;
static unsigned rf_last_callback_kind, rf_last_callback_status;
static struct rf_trace {
    uint64_t ms;
    unsigned kind, status, size, offset;
} rf_trace[RF_TRACE_MAX];
static unsigned rf_trace_count, rf_trace_used, rf_trace_overflow, rf_trace_dropped;
static unsigned char rf_trace_bytes[RF_TRACE_BYTES];
static uint32_t bt_rfcomm_read_u32(const void *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static unsigned bt_rfcomm_read_u16(const void *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
static uint64_t bt_rfcomm_now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        return 0;
    }
    return (uint64_t)t.tv_sec * 1000 + (unsigned)t.tv_nsec / 1000000;
}
#include "bt_auth_backend.h"
#include "bt_wireless_config.h"
#include "bt_rfcomm_link_state.h"
#include "bt_iap2_identity.h"
static unsigned char rf_local_address[6];
static unsigned rf_identity_runtime;
static uint64_t rf_auth_success_at;
#include "bt_wireless_runtime.h"
const char *bt_wireless_error(void) {
    return bw_error;
}
int bt_wireless_prepare(const char *token) {
    return bt_wireless_runtime_prepare(token);
}
int bt_auth_prepare(void) {
    return bt_auth_backend_prepare();
}
static int rf_open_slot = -2, rf_open_state = -2;

/* Caller holds the SDK mutex. Read only project-owned channel/packet storage;
 * never dereference queue links, log addresses/payloads, or schedule native TX.
 * Queue/packet parent and raw+A8 boundaries are exercised by the saved-ARM oracle. */
static void bt_rfcomm_marker_diagnostic(const char *stage, int status, uint64_t now) {
    const unsigned char *channel = (const unsigned char *)rf_channel;
    uint32_t head = bt_rfcomm_read_u32(channel + RF_CHANNEL_TX_QUEUE_OFFSET);
    uint32_t parent =
        bt_rfcomm_read_u32((const unsigned char *)rf_packets[0] + RF_PACKET_CHANNEL_OFFSET);
    unsigned empty = head == (uint32_t)(uintptr_t)(channel + RF_CHANNEL_TX_QUEUE_OFFSET);
    unsigned first_marker = head == (uint32_t)(uintptr_t)rf_packets[0];
    cp_log_printf(
        "bt_marker stage=%s generation=%llu mono_ms=%llu age_ms=%llu "
        "sent=%u done=%u send_rc=%d status=%d channel_owned=%u channel_state=%u "
        "channel_flags_raw=%u queue_empty=%u queue_first_marker=%u "
        "packet_owner_matches=%u channel_tx_raw_a8=%u "
        "last_callback_kind=%u last_callback_status=%u last_callback_age_ms=%llu "
        "rx_events=%llu rx_bytes=%llu\n",
        stage, (unsigned long long)rf_generation, (unsigned long long)now,
        (unsigned long long)(now >= rf_marker_submitted_at ? now - rf_marker_submitted_at : 0),
        rf_sent[0], rf_done[0], rf_send_rc[0], status, (unsigned)(RF_OWNED(rf_channel) != 0),
        channel[RF_CHANNEL_STATE_OFFSET], channel[RF_CHANNEL_FLAGS_OFFSET], empty, first_marker,
        parent == (uint32_t)(uintptr_t)rf_channel,
        bt_rfcomm_read_u16(channel + RF_CHANNEL_TX_RAW_A8_OFFSET), rf_last_callback_kind,
        rf_last_callback_status,
        (unsigned long long)(rf_last_callback_at && now >= rf_last_callback_at
                                 ? now - rf_last_callback_at
                                 : 0),
        (unsigned long long)rf_rx_events, (unsigned long long)rf_rx_bytes);
    rf_marker_diag_at = now;
}
static void bt_rfcomm_marker_pending(uint64_t now) {
    if (rf_sent[0] && !rf_done[0] && !rf_closed && now >= rf_marker_diag_at &&
        now - rf_marker_diag_at >= RF_MARKER_HEARTBEAT_MS) {
        bt_rfcomm_marker_diagnostic("pending", RF_MARKER_STATUS_UNAVAILABLE, now);
    }
}
static unsigned rf_auth_job;
static int rf_auth_result;
/* Only this worker accesses child state; callbacks never spawn/read/wait. */
static void bt_rfcomm_auth_io(void) {

    unsigned char challenge[20];
    unsigned request = 0;
    if (rf_auth_job && !rf_auth_result) {
        rf_auth_result = bt_auth_backend_poll();
    }
    if (pthread_mutex_trylock(rf_mutex)) {
        return;
    }
    if (rf_auth_result) {
        rf_link.backend_error = (unsigned)ab_error;
        if (!rf_expired && !rf_closed) {
            iap2_bt_auth_backend_result(&rf_link, rf_auth_result > 0, ab_bytes + 8,
                                        ab_used >= 8 ? ab_used - 8 : 0);
        }
        rf_auth_job = 0;
        rf_auth_result = 0;
    }
    if (!rf_auth_job && rf_link.core.backend_request && !rf_expired && !rf_closed &&
        !iap2_bt_link_auth_stop_code(&rf_link)) {
        request = rf_link.core.backend_request;
        memcpy(challenge, rf_link.core.challenge, 20);
        rf_auth_job = request;
    }
    pthread_mutex_unlock(rf_mutex);
    if (request && !bt_auth_backend_start(request, challenge)) {
        rf_auth_result = -1;
    }
}
static void bt_rfcomm_record(unsigned kind, unsigned status, const void *data, unsigned size) {
    struct rf_trace *t;
    if (size && !data) {
        rf_fault = 1;
        return;
    }
    /* Only metadata consumes storage in wireless mode. */
    size = 0;
    if (rf_trace_overflow || rf_trace_count == RF_TRACE_MAX ||
        size > RF_TRACE_BYTES - rf_trace_used) {
        /* Diagnostic capacity must never stop the transport. Keep the first
         * events and saturate the dropped count rather than wrapping it. */
        rf_trace_overflow = 1;
        if (rf_trace_dropped < UINT_MAX) {
            rf_trace_dropped++;
        }
        return;
    }
    t = &rf_trace[rf_trace_count++];
    t->ms = bt_rfcomm_now_ms();
    t->kind = kind;
    t->status = status;
    t->size = size;
    t->offset = rf_trace_used;
    /* Wi-Fi credentials can occur in either direction; retain event metadata
     * only in this mode. No packet bytes enter the persistent text trace. */
    t->size = 0;
    size = 0;
    (void)data;
    rf_trace_used += size;
}
static void bt_rfcomm_request_close(void) {
    unsigned state = ((unsigned char *)rf_channel)[RF_CHANNEL_STATE_OFFSET];
    /* Wrapper alone is insufficient: first prove the table still owns OUR DLC. */
    if (rf_attempted && !rf_closed && !rf_close_called && RF_OWNED(rf_channel) &&
        (state == RF_CHANNEL_OPEN || state == RF_CHANNEL_CLOSING)) {
        rf_close_called = 1; /* Set before call: completion may be synchronous. */
        rf_close_rc = RF_CLOSE(rf_channel);
        bt_rfcomm_record(103, (unsigned)rf_close_rc, NULL, 0);
    }
}
static void bt_rfcomm_callback(void *channel, const unsigned char *event) {
    unsigned kind, status, n, i;
    const void *data;
    if (!rf_mutex || pthread_mutex_lock(rf_mutex)) {
        return;
    }
    if (channel != rf_channel) {
        /* A prior generation's channel/packets/link are retained permanently.
         * Only its own late successful open may require a native close. */
        if (event && event[0] == RF_EVENT_OPEN &&
            !bt_rfcomm_read_u16(event + RF_EVENT_STATUS_OFFSET) && RF_OWNED(channel)) {
            RF_CLOSE(channel);
        }
        cp_log_puts("bt_phone stage=stale_rfcomm_callback");
        goto end;
    }
    if (channel != rf_channel || !event) {
        rf_fault = 2;
        goto end;
    }
    kind = event[0];
    status = bt_rfcomm_read_u16(event + RF_EVENT_STATUS_OFFSET);
    rf_last_callback_at = bt_rfcomm_now_ms();
    rf_last_callback_kind = kind;
    rf_last_callback_status = status;
    n = 0;
    data = NULL;
    if (kind == RF_EVENT_DATA) {
        n = bt_rfcomm_read_u16(event + RF_EVENT_DATA_LENGTH_OFFSET);
        data = (const void *)(uintptr_t)bt_rfcomm_read_u32(event + RF_EVENT_POINTER_OFFSET);
    }
    bt_rfcomm_record(
        kind,
        kind == RF_EVENT_CLOSED ? bt_rfcomm_read_u16(event + RF_EVENT_CLOSE_REASON_OFFSET) : status,
        data, n);
    if (kind == RF_EVENT_OPEN) {
        if (status || rf_connected || rf_closed) {
            rf_fault = 3;
        } else {
            rf_connected = 1;
            rf_opened_at = bt_rfcomm_now_ms();
        }
    } else if (kind == RF_EVENT_CLOSED) {
        rf_closed = 1;
        if (rf_sent[0]) {
            bt_rfcomm_marker_diagnostic("closed",
                                        bt_rfcomm_read_u16(event + RF_EVENT_CLOSE_REASON_OFFSET),
                                        rf_last_callback_at);
        }
    } else if (kind == RF_EVENT_DATA) {
        if (!rf_connected || rf_closed || n > RF_RECEIVE_MAX_BYTES || (n && !data)) {
            rf_fault = 4;
        } else {
            ++rf_rx_events;
            rf_rx_bytes += n;
            if (rf_credits < RF_CREDIT_MAX) {
                rf_credits++;
            } else {
                rf_fault = 5;
            }
            if (!rf_expired && !rf_close_called) {
                unsigned waiting = rf_link.core.waiting && rf_link.core.waiting_submitted;
                unsigned sequence = rf_link.core.waiting_sequence;
                iap2_bt_link_feed(&rf_link, data, n);
                if (waiting && !rf_link.core.waiting && bw_start_wait_generation) {
                    cp_log_printf("bt_startup stage=start_transport_ack mono_ms=%llu "
                                  "si_generation=%llu slot=%u sequence=%u\n",
                                  (unsigned long long)bt_rfcomm_now_ms(),
                                  (unsigned long long)bw_start_wait_generation, bw_start_wait_slot,
                                  sequence);
                    bw_start_wait_generation = 0;
                }
            }
        }
    } else if (kind == RF_EVENT_SENT) {
        uint32_t packet = bt_rfcomm_read_u32(event + RF_EVENT_POINTER_OFFSET);
        for (i = 0; i < IAP2_BT_LINK_TX; i++) {
            if (packet == (uint32_t)(uintptr_t)rf_packets[i]) {
                break;
            }
        }
        if (i == IAP2_BT_LINK_TX || !rf_sent[i] || rf_done[i]) {
            rf_fault = 6;
        } else {
            rf_done[i] = 1;
            if (!i) {
                bt_rfcomm_marker_diagnostic("complete", status, rf_last_callback_at);
            }
            if (bw_start_tx_generation[i]) {
                cp_log_printf("bt_startup stage=start_sdk_complete mono_ms=%llu "
                              "si_generation=%llu slot=%u status=%u\n",
                              (unsigned long long)bt_rfcomm_now_ms(),
                              (unsigned long long)bw_start_tx_generation[i], i, status);
            }
            if (status) {
                rf_fault = 7;
            }
        }
    } else if (kind == 1 || (kind == 3 && status)) {
        rf_fault = 8;
    }
    /* If the worker timed out in a pending state, a late open is closed here.
     * No payload is sent from this path; storage remains valid after reporting. */
    if (__sync_fetch_and_add(&rf_abort, 0)) {
        rf_expired = 1;
    }
    if (rf_expired && kind == RF_EVENT_OPEN) {
        bt_rfcomm_request_close();
    }
end:
    pthread_mutex_unlock(rf_mutex);
}

/* Called under the outer SDK mutex, before SDP submission. */
int bt_rfcomm_prepare(int fd) {
    uint32_t mutex = 0;
    if (pread(fd, &mutex, 4, 0x2d4e78) != 4 || !mutex || (mutex & 3)) {
        return 0;
    }
    rf_mutex = (pthread_mutex_t *)(uintptr_t)mutex;
    rf_memory_fd = fd;
    rf_start = bt_rfcomm_now_ms();
    if (!rf_start) {
        return 0;
    }
    rf_deadline = rf_start + 30000;
    rf_gate = 1;
    iap2_bt_link_init(&rf_link);
    rf_link.application_message = bt_wireless_runtime_message;
    if (!bt_iap2_read_local_address(fd, rf_local_address)) {
        return 0;
    }
    rf_link.core.identity_size = bt_wireless_runtime_build_identity(
        rf_link.core.identity, sizeof(rf_link.core.identity), rf_local_address);
    if (!rf_link.core.identity_size) {
        return 0;
    }
    /* Preparation precedes SDK callbacks; generation is immutable for this link. */
    if (bw_link_generation == UINT64_MAX) {
        return 0;
    }
    ++bw_link_generation;
    rf_identity_runtime = 1;
    return 1;
}
/* Run within the successful SDP callback while its remote is live, like stock
 * OBEX 0x24e6a8 -> 0x277644. Acquire the SDK mutex explicitly and recursively.
 * Deliberately accept only the exact descriptor shape observed on this iPhone;
 * channel byte is discovered, never hard-coded. Other shapes cause no connect. */
void bt_rfcomm_on_sdp(uint32_t remote, const unsigned char *data, unsigned size) {
    static const unsigned char prefix[22] = {0,    0x15, 0x35, 0x13, 0x35, 0x11, 9, 0,
                                             4,    0x35, 0x0c, 0x35, 3,    0x19, 1, 0,
                                             0x35, 5,    0x19, 0,    3,    8};
    unsigned char kind = 0, state = 0;
    unsigned char *c = (unsigned char *)rf_channel;
    if (!rf_mutex || pthread_mutex_lock(rf_mutex)) {
        return;
    }
    if (__sync_fetch_and_add(&rf_abort, 0) || !rf_gate || rf_attempted ||
        bt_rfcomm_now_ms() > rf_deadline) {
        goto end;
    }
    rf_gate = 0;
    if (size != 24 || !data || memcmp(data, prefix, 22) || data[23] || !data[22] || data[22] > 30) {
        rf_fault = 9;
        goto end;
    }
    if (!remote || remote > UINT32_MAX - 0x230 ||
        pread(rf_memory_fd, &kind, 1, remote + 0xc) != 1 || kind != 1 ||
        pread(rf_memory_fd, &state, 1, remote + 0x26) != 1 || state != 3) {
        rf_fault = 10;
        goto end;
    }
    {
        unsigned char current[6];
        if (!bt_iap2_read_local_address(rf_memory_fd, current) || !rf_identity_runtime ||
            memcmp(current, rf_local_address, 6)) {
            rf_fault = 14;
            goto end;
        }
    }
    if (!bt_rfcomm_observe_link_state(rf_memory_fd, remote, &rf_open_slot, &rf_open_state)) {
        rf_fault = 13;
        goto end;
    }
    rf_channel_number = data[22];
    rf_channel[2] = (uint32_t)(uintptr_t)bt_rfcomm_callback;
    c[0xc] = 0;
    c[0xd] = 2; /* MTU 512 */
    /* priority=0, security descriptor pointer=0: use stock outbound policy. */
    rf_attempted = 1;
    rf_open_rc =
        RF_OPEN((void *)(uintptr_t)remote, (unsigned char)rf_channel_number, rf_channel, 4);
    bt_rfcomm_record(100, (unsigned)rf_open_rc, NULL, 0);
end:
    pthread_mutex_unlock(rf_mutex);
}
static void bt_rfcomm_step(void) {
    unsigned i;
    if (!rf_connected || rf_closed || rf_close_called || rf_expired) {
        return;
    }
    if (iap2_bt_link_auth_stop_code(&rf_link) || rf_link.core.auth_failure) {
        rf_expired = 1;
        bt_rfcomm_request_close();
        return;
    }
    if (rf_fault || iap2_bt_link_error_code(&rf_link)) {
        rf_expired = 1;
        bt_rfcomm_request_close();
        return;
    }
    if (rf_credits) {
        unsigned count = rf_credits;
        rf_credits = 0;
        rf_credit_rc = RF_CREDIT(rf_channel, (unsigned char)count);
        bt_rfcomm_record(104, (unsigned)rf_credit_rc, NULL, 0);
        if (rf_credit_rc) {
            rf_fault = 11;
            rf_expired = 1;
            bt_rfcomm_request_close();
            return;
        }
        if (rf_closed || rf_fault) {
            return;
        }
    }
    /* Allocate a data fragment only after every preceding SDK send completed. */
    /* Unified SI creates the manager only after BT authentication/identity.
     * Its listener liveness gates START, not the initial iAP2 transport. */
    if (!bw_bootstrap_ready) {
        rf_expired = 1;
        bt_rfcomm_request_close();
        return;
    }
    if (bt_rfcomm_now_ms() - rf_opened_at >= 220000) {
        iap2_carplay_finish(&bw_control);
    }
    if (rf_link.next_slot == 3 || rf_done[rf_link.next_slot - 1]) {
        bt_wireless_runtime_tick(&rf_link);
    }
    if (rf_link.next_slot == 3 || rf_done[rf_link.next_slot - 1]) {
        iap2_bt_auth_tick(&rf_link);
    }
    for (i = 0; i < IAP2_BT_LINK_TX; i++) {
        if (!rf_link.tx_size[i] || rf_sent[i]) {
            continue;
        }
        if (i && (!rf_sent[i - 1] || !rf_done[i - 1])) {
            break;
        }
        /* One immutable packet per stage. Never reused, even after completion. */
        rf_packets[i][2] = (uint32_t)(uintptr_t)rf_link.tx[i];
        ((unsigned char *)rf_packets[i])[0xc] = (unsigned char)rf_link.tx_size[i];
        rf_sent[i] = 1;
        if (i == 1) {
            rf_link.core.syn_sent = 1;
        }
        if (i >= RF_CONTROL_FIRST_SLOT && rf_link.tx_size[i] > IAP2_CORE_LINK_HEADER_BYTES) {
            rf_link.core.waiting_submitted = 1;
        }
        if (i >= RF_CONTROL_FIRST_SLOT && rf_link.tx_size[i] > IAP2_CORE_LINK_HEADER_BYTES) {
            bw_start_wait_generation = 0;
            if (rf_link.core.reply_id == IAP2_CONTROL_CARPLAY_START) {
                bw_start_tx_generation[i] = bw_start_generation;
                bw_start_wait_generation = bw_start_generation;
                bw_start_wait_slot = i;
                cp_log_printf("bt_startup stage=start_sdk_submit mono_ms=%llu "
                              "si_generation=%llu slot=%u sequence=%u bytes=%u "
                              "reply_offset=%u reply_size=%u\n",
                              (unsigned long long)bt_rfcomm_now_ms(),
                              (unsigned long long)bw_start_generation, i,
                              rf_link.core.waiting_sequence, rf_link.tx_size[i],
                              rf_link.core.reply_offset, rf_link.core.reply_size);
            }
        }
        bt_rfcomm_record(RF_TX_TRACE + i, 0, rf_link.tx[i], rf_link.tx_size[i]);
        if (!i) {
            rf_marker_submitted_at = bt_rfcomm_now_ms();
            rf_send_rc[i] = -1; /* Result unavailable during a synchronous callback. */
            bt_rfcomm_marker_diagnostic("submit", RF_MARKER_STATUS_UNAVAILABLE,
                                        rf_marker_submitted_at);
        }
        rf_send_rc[i] = RF_SEND(rf_channel, rf_packets[i]);
        if (!i) {
            bt_rfcomm_marker_diagnostic("result", RF_MARKER_STATUS_UNAVAILABLE, bt_rfcomm_now_ms());
        }
        if (bw_start_tx_generation[i]) {
            cp_log_printf("bt_startup stage=start_sdk_result mono_ms=%llu "
                          "si_generation=%llu slot=%u result=%d pending=%u\n",
                          (unsigned long long)bt_rfcomm_now_ms(),
                          (unsigned long long)bw_start_tx_generation[i], i, rf_send_rc[i],
                          rf_send_rc[i] == RF_SDK_SEND_PENDING);
        }
        bt_rfcomm_record(RF_RC_TRACE + i, (unsigned)rf_send_rc[i], NULL, 0);
        if (rf_send_rc[i] != RF_SDK_SEND_PENDING) {
            rf_fault = 12;
            rf_expired = 1;
            bt_rfcomm_request_close();
            return;
        }
        break;
    }
    if (rf_link.core.auth_success && rf_link.core.identify_accepted && !rf_auth_success_at) {
        rf_auth_success_at = bt_rfcomm_now_ms();
    }
    if (bt_rfcomm_now_ms() - rf_opened_at >= 240000 || rf_link.core.auth_failure ||
        iap2_bt_link_auth_stop_code(&rf_link)) {
        rf_expired = 1;
        bt_rfcomm_request_close();
    }
}
/* Worker only, outside SDK lock. Logs a snapshot; callbacks never access FILE.
 * Final report does not destroy any channel, packet, mutex or payload storage. */
#include "bt_connection_progress.h"
static struct bt_connection_progress rf_progress_state;
static void bt_rfcomm_progress(void) {
    struct bt_connection_snapshot s;
    uint64_t ms = bt_rfcomm_now_ms() - rf_start;
    memset(&s, 0, sizeof(s));
    if (pthread_mutex_trylock(rf_mutex)) {
        bt_connection_progress_busy(&rf_progress_state, ms);
        return;
    }
    bt_rfcomm_marker_pending(bt_rfcomm_now_ms());
    s.attempted = rf_attempted;
    s.open_rc = rf_open_rc;
    s.connected = rf_connected;
    s.closed = rf_closed;
    s.marker_sent = rf_sent[0];
    s.marker_done = rf_done[0];
    s.marker_rc = rf_sent[0] ? rf_send_rc[0] : -1;
    s.rx_events = rf_rx_events;
    s.rx_bytes = rf_rx_bytes;
    s.detected = rf_link.core.detected;
    s.syn = rf_link.core.peer_syn;
    s.ack = rf_link.core.peer_ack;
    s.mfi = rf_link.core.auth_success;
    s.identified = rf_link.core.identify_accepted;
    s.failure = rf_link.core.auth_failure;
    s.stop = iap2_bt_link_auth_stop_code(&rf_link);
    s.fault = rf_fault ? rf_fault : iap2_bt_link_error_code(&rf_link);
    s.waiting = rf_link.core.waiting;
    s.reply = rf_link.core.reply_size;
    s.backend = rf_link.core.backend_request;
    s.authorized = bw_gate_ready;
    s.subscriptions = bw_control.subscriptions;
    s.wifi = bw_control.pre_wifi + bw_control.post_wifi;
    s.starts = bw_control.starts;
    s.stops = bw_control.stops;
    s.packets = rf_link.core.control_packets;
    s.info_bt_match = bw_info_bt_match;
    s.carplay_seen = bw_control.carplay_seen;
    s.carplay_available = bw_control.carplay_available;
    s.wireless_seen = bw_control.wireless_seen;
    s.wireless_available = bw_control.wireless_seen && !bw_control.unavailable;
    s.reject_count = rf_link.reject_count;
    s.reject_invalid = rf_link.reject_invalid;
    memcpy(s.reject_tags, rf_link.reject_tags, sizeof(s.reject_tags));
    pthread_mutex_unlock(rf_mutex);
    s.backend_errno = ab_errno; /* worker-owned, never written by SDK callback */
    bt_connection_progress_emit(&rf_progress_state, &s, ms);
}
void bt_rfcomm_report(FILE *out) {
    struct timespec delay = {0, 50000000};
    unsigned tries, i, j;
    if (!rf_mutex) {
        bt_diag_puts("rf_stop=not_prepared\n", out);
        return;
    }
    for (tries = 0; tries < 5600; tries++) {
        bt_rfcomm_progress();
        if (!bt_cm_session_current()) {
            __sync_lock_test_and_set(&rf_abort, 1);
        }
        if (!pthread_mutex_trylock(rf_mutex)) {
            if (!rf_attempted) {
                rf_gate = 0;
                pthread_mutex_unlock(rf_mutex);
                break;
            }
            if (__sync_fetch_and_add(&rf_abort, 0)) {
                rf_expired = 1;
                bt_rfcomm_request_close();
            }
            bt_rfcomm_step();
            if (bt_rfcomm_now_ms() - rf_start >= 270000) {
                rf_expired = 1;
                bt_rfcomm_request_close();
            }
            if (rf_closed || (rf_open_rc != RF_SDK_OPEN_PENDING && !RF_OWNED(rf_channel))) {
                rf_expired = 1;
                pthread_mutex_unlock(rf_mutex);
                break;
            }
            pthread_mutex_unlock(rf_mutex);
        }
        bt_rfcomm_auth_io();
        bt_wireless_runtime_poll(out);
        nanosleep(&delay, NULL);
    }
    bt_rfcomm_progress();
    __sync_lock_test_and_set(&bw_manager_gate, 0);
    bt_bootstrap_client_close(&bw_bootstrap_client);
    bt_wireless_runtime_splash_close();
    /* Close/reap only our child; never leave a signing job running after report. */
    if (ab_pid) {
        kill(ab_pid, SIGKILL);
    }
    for (tries = 0; (ab_pid || ab_fd >= 0) && tries < 40; tries++) {
        if (bt_auth_backend_poll()) {
            break;
        }
        nanosleep(&delay, NULL);
    }
    /* Leave late-open cleanup enabled even if no final lock can be obtained.
     * Atomic write used only for this timeout flag; SDK lock guards normal state. */
    __sync_lock_test_and_set(&rf_abort, 1);
    for (tries = 0; tries < 20; tries++) {
        if (!pthread_mutex_trylock(rf_mutex)) {
            break;
        }
        nanosleep(&delay, NULL);
    }
    if (tries == 20) {
        bt_diag_puts("rf_stop=sdk_busy_at_report\n", out);
        return;
    }
    rf_gate = 0;
    rf_expired = 1;
    bt_rfcomm_request_close();
    /* Copy a bounded snapshot, then release the SDK before file I/O. */
    {
        struct rf_trace traces[RF_TRACE_MAX];
        unsigned char bytes[RF_TRACE_BYTES];
        unsigned count = rf_trace_count, used = rf_trace_used, overflow = rf_trace_overflow;
        unsigned dropped = rf_trace_dropped;
        unsigned attempted = rf_attempted, channel = rf_channel_number, connected = rf_connected,
                 closed = rf_closed;
        unsigned fault = rf_fault, link_error = iap2_bt_link_error_code(&rf_link),
                 detected = rf_link.core.detected;
        unsigned syn = rf_link.core.peer_syn, ack = rf_link.core.peer_ack,
                 close_called = rf_close_called;
        unsigned sent[IAP2_BT_LINK_TX], done[IAP2_BT_LINK_TX], window = rf_link.core.peer_window,
                                                               length = rf_link.core.peer_length;
        unsigned retx = rf_link.core.peer_retransmit, acktime = rf_link.core.peer_acktime;
        unsigned final_state = ((unsigned char *)rf_channel)[0x5c];
        unsigned final_owned = rf_attempted && RF_OWNED(rf_channel);
        int open_rc = rf_open_rc, close_rc = rf_close_rc, send_rc[IAP2_BT_LINK_TX];
        memcpy(traces, rf_trace, sizeof(traces));
        memcpy(bytes, rf_trace_bytes, used);
        memcpy(sent, rf_sent, sizeof(sent));
        memcpy(done, rf_done, sizeof(done));
        memcpy(send_rc, rf_send_rc, sizeof(send_rc));
        unsigned csm_pending = rf_link.core.csm_used, link_pending = rf_link.core.used;
        unsigned packets = rf_link.core.control_packets,
                 duplicates = rf_link.core.duplicate_packets, acks = rf_link.ack_slots;
        unsigned auth_values[] = {rf_link.core.identify_sent,
                                  rf_link.core.identify_accepted,
                                  rf_link.core.certificate_requests,
                                  rf_link.core.certificate_sent,
                                  rf_link.core.challenge_requests,
                                  rf_link.core.signature_sent,
                                  rf_link.core.auth_success,
                                  rf_link.core.auth_failure,
                                  iap2_bt_link_auth_stop_code(&rf_link),
                                  rf_link.backend_error,
                                  rf_link.next_slot,
                                  rf_link.core.waiting,
                                  rf_link.core.reply_size,
                                  rf_link.core.backend_request};
        const char *auth_stop_name = iap2_bt_link_auth_stop_name(&rf_link);
        const char *link_error_name = iap2_bt_link_failure_name(&rf_link);
        const char *auth_keys[] = {"identify_sent",
                                   "identify_accepted",
                                   "certificate_requests",
                                   "certificate_sent",
                                   "challenge_requests",
                                   "signature_sent",
                                   "success",
                                   "failure",
                                   "stop",
                                   "backend_error",
                                   "slots",
                                   "waiting_ack",
                                   "reply_pending",
                                   "backend_pending"};
        unsigned reject_count = rf_link.reject_count, reject_invalid = rf_link.reject_invalid,
                 reject_tags[32];
        memcpy(reject_tags, rf_link.reject_tags, sizeof(reject_tags));
        pthread_mutex_unlock(rf_mutex);
        bt_diag_printf(
            out,
            "rf_probe=v1\nrf_attempted=%u\nrf_channel=%u\nrf_open_rc=%d\n"
            "rf_connected=%u\nrf_closed=%u\nrf_close_called=%u\nrf_close_rc=%d\n"
            "rf_fault=%u\nrf_link_error=%u\nrf_detected=%u\nrf_peer_syn=%u\nrf_peer_ack=%u\n"
            "rf_peer_window=%u\nrf_peer_length=%u\nrf_peer_retransmit_ms=%u\nrf_peer_ack_ms=%u\n"
            "rf_trace_overflow=%u\nrf_trace_dropped=%u\nrf_storage_retained=1\n",
            attempted, channel, open_rc, connected, closed, close_called, close_rc, fault,
            link_error, detected, syn, ack, window, length, retx, acktime, overflow, dropped);
        bt_diag_printf(out, "rf_link_error_name=%s\n", link_error_name);
        for (i = 0; i < IAP2_BT_LINK_TX; i++) {
            bt_diag_printf(out, "rf_tx%u_sent=%u\nrf_tx%u_rc=%d\nrf_tx%u_done=%u\n", i, sent[i], i,
                           send_rc[i], i, done[i]);
        }
        bt_diag_printf(out, "rf_final_state=%u\nrf_final_owned=%u\n", final_state, final_owned);
        for (i = 0; i < count; i++) {
            bt_diag_printf(out, "rf_trace %llu kind=%u status=%u bytes=",
                           (unsigned long long)(traces[i].ms - rf_start), traces[i].kind,
                           traces[i].status);
            for (j = 0; j < traces[i].size; j++) {
                bt_diag_printf(out, "%02x", bytes[traces[i].offset + j]);
            }
            bt_diag_puts("\n", out);
        }
        bt_diag_printf(out,
                       "control_probe=v1\ncontrol_partial=%u\ncontrol_link_partial=%u\n"
                       "control_packets=%u\ncontrol_duplicates=%u\ncontrol_ack_slots=%u\n",
                       csm_pending, link_pending, packets, duplicates, acks);
        bt_diag_printf(out,
                       "auth_backend_version=3\nauth_backend_stage=%s\nauth_backend_errno=%d\n"
                       "auth_child_started=%u\nauth_spawn_api=%s\n",
                       ab_stage, ab_errno, ab_child_started, ab_api);
        bt_diag_printf(out, "rf_before_open_slot=%d\nrf_before_open_state=%d\n", rf_open_slot,
                       rf_open_state);
        bt_diag_printf(
            out, "auth_identity_bt_component=%u\nauth_identity_bt_source=stock_read_bd_addr\n",
            rf_identity_runtime);
        bt_diag_puts("auth_probe=v1\n", out);
        bt_diag_printf(out, "auth_stop_name=%s\n", auth_stop_name);
        for (i = 0; i < sizeof(auth_values) / sizeof(auth_values[0]); i++) {
            bt_diag_printf(out, "auth_%s=%u\n", auth_keys[i], auth_values[i]);
        }
        bt_diag_printf(out, "auth_child_pending=%u\nauth_child_status=%d\n", ab_pid ? 1u : 0u,
                       ab_status);
        bt_diag_printf(out, "auth_reject_count=%u\nauth_reject_invalid=%u\n", reject_count,
                       reject_invalid);
        for (i = 0; i < reject_count; i++) {
            bt_diag_printf(out, "auth_reject_tag%u=%u\n", i, reject_tags[i]);
        }
        bt_wireless_runtime_report(out);
        bt_diag_puts("rf_report_complete=1\n", out);
    }
}

/* Caller holds the SDK mutex after report, before retiring this generation.
 * Never retry an admitted channel or a failed iAP2/authentication session. */
int bt_rfcomm_retryable_open(void) {
    return rf_attempted && rf_open_rc == RF_SDK_OPEN_REJECTED && !rf_connected && !rf_closed &&
           !rf_fault && !RF_OWNED(rf_channel);
}

/* Called with SDK mutex held, only after the previous worker has completed.
 * Native buffers and remote-name commands are never reused across generations. */
int bt_rfcomm_begin_generation(uint64_t generation) {
    if (rf_generation_count == BT_PHONE_TASK_LIMIT || ab_pid || ab_fd >= 0) {
        return 0;
    }
    struct rf_native_generation *fresh = calloc(1, sizeof(*fresh));
    if (!fresh) {
        free(fresh);
        return 0;
    }
    fresh->next = rf_retained;
    rf_retained = rf_native = fresh;
    ++rf_generation_count;
    rf_generation = generation;
    rf_memory_fd = -1;
    rf_gate = rf_attempted = rf_channel_number = rf_connected = rf_closed = 0;
    rf_expired = rf_close_called = rf_credits = rf_fault = 0;
    __sync_lock_test_and_set(&rf_abort, 0);
    rf_open_rc = rf_close_rc = rf_credit_rc = -1;
    rf_start = rf_opened_at = rf_deadline = 0;
    rf_rx_events = rf_rx_bytes = 0;
    rf_marker_submitted_at = rf_marker_diag_at = rf_last_callback_at = 0;
    rf_last_callback_kind = rf_last_callback_status = 0;
    memset(rf_sent, 0, sizeof(rf_sent));
    memset(rf_done, 0, sizeof(rf_done));
    memset(rf_send_rc, 0, sizeof(rf_send_rc));
    rf_trace_count = rf_trace_used = rf_trace_overflow = rf_trace_dropped = 0;
    rf_identity_runtime = 0;
    rf_auth_success_at = 0;
    rf_auth_job = 0;
    rf_auth_result = 0;
    rf_open_slot = rf_open_state = -2;
    memset(&rf_progress_state, 0, sizeof(rf_progress_state));
    memset(&bw_control, 0, sizeof(bw_control));
    memset(&bw_endpoint, 0, sizeof(bw_endpoint));
    bw_info_bt_match = 0;
    bw_iap_identity_saved = bw_phone_saved = bw_usb_id_saved = bw_name_saved = 0;
    bw_name_wait_reported = 0;
    bw_authorization_wait = NULL;
    bw_alive = bw_gate_ready = bw_bootstrap_ready = bw_ap_ready = 0;
    memset(&bw_wifi, 0, sizeof(bw_wifi));
    bw_error = "none";
    bw_splash_attempted = 0;
    bw_splash_errno = 0;
    bt_bootstrap_client_close(&bw_bootstrap_client);
    bw_bootstrap_client_initialized = bw_bootstrap_acked = bw_service_ready = 0;
    bw_service_generation = bw_manager_ready_at = 0;
    __sync_lock_test_and_set(&bw_manager_gate, 0);
    bw_start_generation = bw_start_wait_generation = 0;
    bw_start_wait_slot = 0;
    memset(bw_start_tx_generation, 0, sizeof(bw_start_tx_generation));
    pthread_mutex_lock(&bw_name_lock);
    bw_name_current = &fresh->name;
    bw_name_deadline_ms = 0;
    bw_name_result_reported = 0;
    pthread_mutex_unlock(&bw_name_lock);
    return 1;
}
void bt_rfcomm_cancel_generation(void) {
    __sync_lock_test_and_set(&rf_abort, 1);
    rf_gate = 0;
    rf_expired = 1;
    bt_rfcomm_request_close();
}
void bt_rfcomm_finish_generation(void) {
    /* No SDK lock here: helper cleanup must not delay native Bluetooth. */
    struct timespec delay = {0, 50000000};
    if (ab_pid) {
        kill(ab_pid, SIGKILL);
    }
    for (unsigned i = 0; (ab_pid || ab_fd >= 0) && i < 40; ++i) {
        if (bt_auth_backend_poll()) {
            break;
        }
        nanosleep(&delay, NULL);
    }
    if (!ab_pid && ab_fd < 0 && ab_path[0]) {
        unlink(ab_path);
    }
}
