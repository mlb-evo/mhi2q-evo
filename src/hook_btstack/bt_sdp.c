/* Single first-page SDP query. No CM connect, RFCOMM or application cancellation. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "bt_phone_abi.h"
#include "bt_sdp_capture.h"
#include "bt_sdp_abi.h"
#include "bt_diagnostics.h"
#include <stdlib.h>
int bt_rfcomm_prepare(int fd);
void bt_rfcomm_on_sdp(uint32_t remote, const unsigned char *data, unsigned size);
#ifndef BT_SDP_QUERY_ADDRESS
#define BT_SDP_QUERY_ADDRESS ((uintptr_t)0x1d0d88u)
#endif

/* Lifetime is the entire process, including timeout/rejection/late callback. */
static uint32_t *query_storage;

static const unsigned char payload[] = {0x35, 0x11, 0x1c, 0,    0,    0,    0,    0xde, 0xca,
                                        0xfa, 0xde, 0xde, 0xca, 0xde, 0xaf, 0xde, 0xca, 0xca,
                                        0xfe, 0x02, 0xa0, 0x35, 0x03, 0x09, 0,    4};
static pthread_mutex_t mailbox_lock = PTHREAD_MUTEX_INITIALIZER;
static struct sdp_capture mailbox;
static int submit_rc = -1;
static unsigned submit_calls;
static const char *selection = "not_observed";

static unsigned query_live;
static uint64_t query_generation;
static uint32_t observed_remote, observed_active, observed_first, observed_last;
static int observed_request;
static unsigned observed_valid;
static uint64_t observed_since;
int bt_cm_session_current(void);
int bt_sdp_begin_generation(uint64_t generation) {
    struct retained_query {
        struct retained_query *next;
        uint32_t words[BT_SDP_QUERY_BYTES / sizeof(uint32_t)];
    };
    static struct retained_query *retained;
    struct retained_query *fresh = calloc(1, sizeof(*fresh));
    if (!fresh) {
        return 0;
    }
    /* Old queries are quarantined until process exit; the lifecycle bounds
     * total generations. No native query/timer ever observes reused storage. */
    fresh->next = retained;
    retained = fresh;
    query_storage = fresh->words;
    query_live = 1;
    query_generation = generation;
    submit_rc = -1;
    submit_calls = 0;
    observed_valid = 0;
    memset(&mailbox, 0, sizeof(mailbox));
    selection = "event_remote";
    return 1;
}
void bt_sdp_retire(void) {
    query_live = 0;
}

static uint32_t bt_sdp_read_u32(const void *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static unsigned bt_sdp_read_u16(const void *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
static int bt_sdp_read_memory(int fd, uint32_t address, void *data, size_t size) {
    ssize_t n;
    if (!address || address > UINT32_MAX - size) {
        return 0;
    }
    do {
        n = pread(fd, data, size, (off_t)address);
    } while (n < 0 && errno == EINTR);
    return n == (ssize_t)size;
}
/* SDK mutex held. Report changes without exposing device addresses or payloads. */
static void bt_sdp_observe_queue(int fd, uint32_t remote, uint32_t active, uint32_t first,
                                 uint32_t last) {
    struct timespec now;
    uint64_t ms = 0;
    unsigned char request;
    int request_kind = -1;
    if (!clock_gettime(CLOCK_MONOTONIC, &now)) {
        ms = (uint64_t)now.tv_sec * 1000 + (unsigned)now.tv_nsec / 1000000;
    }
    if (active && active <= UINT32_MAX - BT_SDP_REQUEST_OFFSET &&
        bt_sdp_read_memory(fd, active + BT_SDP_REQUEST_OFFSET, &request, sizeof(request))) {
        request_kind = request;
    }
    if (!observed_valid) {
        observed_since = ms;
    }
    if (!observed_valid || remote != observed_remote || active != observed_active ||
        first != observed_first || last != observed_last || request_kind != observed_request) {
        cp_log_printf("bt_phone stage=stock_sdp_snapshot generation=%llu mono_ms=%llu "
                      "elapsed_ms=%llu active=%u active_request_raw=%d queue_empty=%u "
                      "queue_first_self=%u queue_last_self=%u\n",
                      (unsigned long long)query_generation, (unsigned long long)ms,
                      (unsigned long long)(ms >= observed_since ? ms - observed_since : 0),
                      active != 0, request_kind,
                      first == remote + BT_SDP_REMOTE_QUEUE_OFFSET &&
                          last == remote + BT_SDP_REMOTE_QUEUE_OFFSET,
                      first == remote + BT_SDP_REMOTE_QUEUE_OFFSET,
                      last == remote + BT_SDP_REMOTE_QUEUE_OFFSET);
    }
    observed_valid = 1;
    observed_remote = remote;
    observed_active = active;
    observed_first = first;
    observed_last = last;
    observed_request = request_kind;
}
static void bt_sdp_callback(const unsigned char *event) {
    unsigned char *query = (unsigned char *)query_storage;
    unsigned kind = event ? event[0] : 0;
    int matched =
        event && bt_sdp_read_u32(event + BT_SDP_EVENT_QUERY_OFFSET) == (uint32_t)(uintptr_t)query;
    if (!matched || !query_live || !bt_cm_session_current()) {
        cp_log_printf("bt_phone stage=stale_sdp_callback generation=%llu\n",
                      (unsigned long long)query_generation);
        return;
    }
    const void *response = NULL;
    unsigned length = 0;
    /* query belongs to us; response is borrowed only during this callback. */
    if (matched && kind == BT_SDP_EVENT_RESPONSE) {
        response = (const void *)(uintptr_t)bt_sdp_read_u32(query + BT_SDP_RESPONSE_OFFSET);
        length = bt_sdp_read_u16(query + BT_SDP_RESPONSE_LENGTH_OFFSET);
    }
    if (pthread_mutex_lock(&mailbox_lock)) {
        return;
    }
    sdp_capture_event(&mailbox, matched, kind, event ? event[1] : 0,
                      matched ? bt_sdp_read_u16(query + BT_SDP_ERROR_OFFSET) : 0, response, length);
    pthread_mutex_unlock(&mailbox_lock);
    if (matched && kind == BT_SDP_EVENT_RESPONSE && event[1] == 0 &&
        length <= BT_SDP_RESPONSE_MAX_BYTES) {
        bt_rfcomm_on_sdp(bt_sdp_read_u32(query + BT_SDP_REMOTE_OFFSET), response, length);
    }
}

static int bt_sdp_submit_selected(int fd, uint32_t remote) {
    uint32_t active, first, last;
    unsigned char kind, state;
    unsigned char *query = (unsigned char *)query_storage;
    typedef unsigned char (*query_fn)(void *, unsigned char);
    if (submit_calls) {
        selection = "already_attempted";
        return -1;
    }
    if (!bt_sdp_read_memory(fd, remote + BT_PHONE_REMOTE_KIND_OFFSET, &kind, 1) ||
        !bt_sdp_read_memory(fd, remote + BT_PHONE_REMOTE_STATE_OFFSET, &state, 1) ||
        !bt_sdp_read_memory(fd, remote + BT_SDP_REMOTE_ACTIVE_OFFSET, &active, 4) ||
        !bt_sdp_read_memory(fd, remote + BT_SDP_REMOTE_QUEUE_OFFSET, &first, 4) ||
        !bt_sdp_read_memory(fd, remote + BT_SDP_REMOTE_QUEUE_LAST_OFFSET, &last, 4)) {
        goto invalid;
    }
    if (kind != BT_PHONE_REMOTE_KIND || state != BT_PHONE_REMOTE_CONNECTED) {
        selection = "remote_not_ready";
        return 0;
    }
    bt_sdp_observe_queue(fd, remote, active, first, last);
    /* ME_SdpQuery owns serialization. The pinned ARM wrapper enqueues behind
     * an active stock request and schedules us after it completes. Waiting for
     * an empty queue or RFCOMM stability here misses short-lived connections. */
    memset(query_storage, 0, BT_SDP_QUERY_BYTES);
    query_storage[BT_SDP_REMOTE_OFFSET / sizeof(uint32_t)] = remote;
    query[BT_SDP_REQUEST_OFFSET] = BT_SDP_REQUEST_SEARCH_ATTRIBUTES;
    query_storage[BT_SDP_PAYLOAD_OFFSET / sizeof(uint32_t)] = (uint32_t)(uintptr_t)payload;
    query[BT_SDP_PAYLOAD_LENGTH_OFFSET] = sizeof(payload); /* 26 bytes, little-endian uint16. */
    query_storage[BT_SDP_CALLBACK_OFFSET / sizeof(uint32_t)] = (uint32_t)(uintptr_t)bt_sdp_callback;
    selection = "sdk_queue_submit";
    if (!bt_rfcomm_prepare(fd)) {
        selection = "rfcomm_prepare_failed";
        return -1;
    }
    ++submit_calls; /* Never retry, including synchronous rejection. */
    submit_rc = ((query_fn)BT_SDP_QUERY_ADDRESS)(query_storage, 0);
    return 1;
invalid:
    selection = "invalid_remote";
    return -1;
}
int bt_sdp_submit_remote(int fd, uint32_t remote) {
    if (!query_live || !bt_cm_session_current()) {
        return -1;
    }
    return bt_sdp_submit_selected(fd, remote);
}
const char *bt_sdp_wait_reason(void) {
    return selection;
}

void bt_sdp_report(FILE *out) {
    struct sdp_capture copy;
    struct timespec delay = {1, 0};
    unsigned i, tries;
    int rc;
    bt_diag_printf(out, "selection=%s\nsubmit_calls=%u\nsubmit_rc=%d\n", selection, submit_calls,
                   submit_rc);
    memset(&copy, 0, sizeof(copy));
    for (tries = 0; tries <= 30; ++tries) {
        rc = pthread_mutex_lock(&mailbox_lock);
        if (rc) {
            bt_diag_printf(out, "stop=mailbox_lock rc=%d\n", rc);
            return;
        }
        copy = mailbox;
        rc = pthread_mutex_unlock(&mailbox_lock);
        if (rc) {
            bt_diag_printf(out, "stop=mailbox_unlock rc=%d\n", rc);
            return;
        }
        if (copy.count || submit_rc != 2 || tries == 30) {
            break;
        }
        if (!bt_cm_session_current()) {
            break;
        }
        nanosleep(&delay, NULL);
    }
    bt_diag_printf(out,
                   "callbacks=%u\nquery_matched=%u\nevent=%u\nstatus=%u\nerror=%u\n"
                   "response_length=%u\ncopy_ok=%u\nresponse_hex=",
                   copy.count, copy.matched, copy.event, copy.status, copy.error, copy.length,
                   copy.copy_ok);
    if (copy.copy_ok && copy.event == 0x46) {
        for (i = 0; i < copy.length; ++i) {
            bt_diag_printf(out, "%02x", copy.data[i]);
        }
    }
    bt_diag_puts("\n", out);
    if (copy.count == 1 && copy.matched && copy.copy_ok) {
        bt_diag_puts("complete sdp_observation=1\n", out);
    } else {
        bt_diag_puts("stop=no_complete_callback\n", out);
    }
    bt_diag_puts("query_storage_retained=1\nforced_cancel=0\n", out);
    bt_diag_puts("rfcomm_delegated=1\n", out);
}
