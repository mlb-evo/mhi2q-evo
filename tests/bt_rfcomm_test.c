#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include "../src/common/async_log.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static unsigned opens, sends, closes, credits, owned = 1;
static int fake_link_state = -1;
static unsigned fake_send_pending;
static unsigned char fake_local[6] = {0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
static unsigned fake_local_unreadable;
static unsigned char fake_open(void *, unsigned char, void *, unsigned char);
static unsigned char fake_send(void *, void *);
static unsigned char fake_close(void *);
static unsigned char fake_credit(void *, unsigned char);
static int fake_owned(void *);
static ssize_t fake_pread(int, void *, size_t, off_t);
#define RF_OPEN fake_open
#define RF_SEND fake_send
#define RF_CLOSE fake_close
#define RF_CREDIT fake_credit
#define RF_OWNED fake_owned
#define pread fake_pread
#include "../src/common/iap2/iap2_bt_link.h"
#include "../src/common/iap2/iap2_carplay_control.h"
#include "../src/hook_btstack/bt_bootstrap_client.h"
#ifdef BT_START_TRACE_TEST
#include "../src/common/iap2/iap2_carplay_control.h"
#include "../src/common/async_log.h"
static uint64_t bw_start_generation, bw_start_tx_generation[IAP2_BT_LINK_TX];
static uint64_t bw_start_wait_generation;
static unsigned bw_start_wait_slot;
static const unsigned char *test_callback_data;
static unsigned test_callback_size;
#endif
static unsigned callback_feeds;
static void fixture_link_feed(struct iap2_bt_link *link, const unsigned char *data, unsigned n) {
    callback_feeds++;
#ifdef BT_START_TRACE_TEST
    if (test_callback_data) {
        data = test_callback_data;
        n = test_callback_size;
    }
#endif
    iap2_bt_link_feed(link, data, n);
}
#define iap2_bt_link_feed fixture_link_feed
#include "bt_rfcomm_adapter_under_test.h"
#undef iap2_bt_link_feed
#undef pread
static pthread_mutex_t test_mutex;
static void event(unsigned kind, unsigned status, void *packet) {
    unsigned char e[16] = {0};
    uint32_t p = (uint32_t)(uintptr_t)packet;
    e[0] = (unsigned char)kind;
    e[2] = (unsigned char)status;
    memcpy(e + 12, &p, 4);
    bt_rfcomm_callback(rf_channel, e);
}
static unsigned char fake_open(void *remote, unsigned char ch, void *channel,
                               unsigned char initial) {
    assert(remote == (void *)0x1000 && ch == 1 && channel == rf_channel && initial == 4);
    opens++;
    ((unsigned char *)channel)[0x5c] = 1;
    event(2, 0, NULL);
    return 2;
}
static unsigned char fake_send(void *channel, void *packet) {
    assert(channel == rf_channel);
    sends++;
    if (fake_send_pending) {
        uint32_t first = (uint32_t)(uintptr_t)packet;
        uint32_t parent = (uint32_t)(uintptr_t)channel;
        /* Independent stock ARM queue/owner/cleanup layout literals. */
        memcpy((unsigned char *)channel + 0x64, &first, 4);
        memcpy((unsigned char *)packet + 0x14, &parent, 4);
        ((unsigned char *)channel)[0x60] = 8;
        ((unsigned char *)channel)[0xa8] = 3;
        return 2;
    }
    event(6, 0, packet);
    return 2;
}
static void *retired_channel;
static unsigned retired_closes;
static unsigned char fake_close(void *channel) {
    if (channel == retired_channel) {
        ++retired_closes;
        return 2;
    }
    assert(channel == rf_channel);
    closes++;
    owned = 0;
    event(4, 0, NULL);
    return 2;
}
static unsigned char fake_credit(void *channel, unsigned char count) {
    assert(channel == rf_channel);
    credits += count;
    return 0;
}
static int fake_owned(void *channel) {
    if (channel == retired_channel) {
        return 1;
    }
    assert(channel == rf_channel);
    return owned;
}
static ssize_t fake_pread(int fd, void *p, size_t n, off_t at) {
    (void)fd;
    if (at == 0x2c1194) {
        uint32_t base = 0x2d5104;
        assert(n == 4);
        memcpy(p, &base, 4);
        return 4;
    }
    if (at == 0x2d5104 + 0x1b4c) {
        assert(n == 6);
        if (fake_local_unreadable) {
            return -1;
        }
        memcpy(p, fake_local, 6);
        return 6;
    }
    if (at == 0x2d5104 + 0x1bc6ec) {
        uint32_t remote = 0x1000;
        assert(n == 4);
        memcpy(p, &remote, 4);
        return 4;
    }
    if (at == 0x2d5104 + 0x1bc702 && fake_link_state >= 0) {
        assert(n == 1);
        *(unsigned char *)p = 2;
        return 1;
    }
    if (at == 0x2d5104 + 0x1bc703 && fake_link_state >= 0) {
        assert(n == 1);
        *(unsigned char *)p = (unsigned char)fake_link_state;
        return 1;
    }
    if (at >= 0x2d5104 + 0x1bc6f8) {
        assert(n == 1);
        *(unsigned char *)p = 0;
        return 1;
    }
    assert(n == 1);
    *(unsigned char *)p = at == 0x100c ? 1 : 3;
    return 1;
}
static void reset(void) {
    memset(rf_channel, 0, sizeof(rf_channel));
    memset(rf_packets, 0, sizeof(rf_packets));
    memset(rf_sent, 0, sizeof(rf_sent));
    memset(rf_done, 0, sizeof(rf_done));
    opens = sends = closes = credits = 0;
    owned = 1;
    rf_attempted = rf_connected = rf_closed = rf_expired = rf_close_called = rf_fault = 0;
    rf_trace_used = rf_trace_count = rf_trace_overflow = rf_trace_dropped = 0;
    rf_credits = rf_abort = callback_feeds = 0;
    rf_rx_events = rf_rx_bytes = 0;
    rf_generation = 99;
    rf_marker_submitted_at = rf_marker_diag_at = rf_last_callback_at = 0;
    rf_last_callback_kind = rf_last_callback_status = 0;
    fake_send_pending = 0;
#ifdef BT_START_TRACE_TEST
    memset(bw_start_tx_generation, 0, sizeof(bw_start_tx_generation));
    bw_start_generation = bw_start_wait_generation = 0;
    bw_start_wait_slot = 0;
    test_callback_data = NULL;
#endif
    rf_gate = 1;
    rf_mutex = &test_mutex;
    rf_start = rf_opened_at = bt_rfcomm_now_ms();
    rf_deadline = rf_start + 30000;
    iap2_bt_link_init(&rf_link);
    assert(bt_iap2_read_local_address(0, rf_local_address));
    rf_identity_runtime = 1;
    rf_link.core.identity_size =
        bt_iap2_build_identity(rf_link.core.identity, sizeof(rf_link.core.identity), auth_identity,
                               sizeof(auth_identity), rf_local_address);
    assert(rf_link.core.identity_size == sizeof(auth_identity) + 38);
}
static void marker_diagnostics_test(void) {
    char text[16384];
    FILE *log = tmpfile();
    assert(log && !cp_log_start(fileno(log), "BT-marker-test"));
    reset();
    rf_attempted = rf_connected = 1;
    ((unsigned char *)rf_channel)[0x5c] = 1;
    fake_send_pending = 1;
    bt_rfcomm_step();
    assert(sends == 1 && !rf_done[0] && rf_send_rc[0] == 2 && !rf_fault);
    unsigned char snapshot[sizeof(rf_channel)];
    memcpy(snapshot, rf_channel, sizeof(snapshot));
    uint64_t at = rf_marker_diag_at;
    bt_rfcomm_marker_pending(at + 4999);
    assert(rf_marker_diag_at == at);
    bt_rfcomm_marker_pending(at + 5000);
    assert(rf_marker_diag_at == at + 5000);
    bt_rfcomm_marker_pending(at + 5001);
    bt_rfcomm_step();
    assert(sends == 1 && !memcmp(snapshot, rf_channel, sizeof(snapshot)));
    event(6, 0x11, rf_packets[0]);
    assert(rf_done[0] && rf_fault == 7);
    bt_rfcomm_marker_pending(at + 10000);
    cp_log_stop();
    rewind(log);
    size_t n = fread(text, 1, sizeof(text) - 1, log);
    text[n] = 0;
    const char *submit = strstr(text, "bt_marker stage=submit generation=99");
    const char *result = strstr(text, "bt_marker stage=result generation=99");
    const char *pending = strstr(text, "bt_marker stage=pending generation=99");
    const char *done = strstr(text, "bt_marker stage=complete generation=99");
    assert(submit && result && pending && done && submit < result && result < pending &&
           pending < done);
    assert(strstr(submit, "sent=1 done=0 send_rc=-1"));
    assert(strstr(result, "channel_owned=1 channel_state=1 channel_flags_raw=8 queue_empty=0 "
                          "queue_first_marker=1 packet_owner_matches=1 channel_tx_raw_a8=3"));
    assert(strstr(done, "status=17") &&
           strstr(done, "last_callback_kind=6 last_callback_status=17"));
    assert(!strstr(pending + 1, "bt_marker stage=pending"));
    assert(!strstr(text, "ff5502") && !strstr(text, "0x"));
    assert(!cp_log_dropped());
    fclose(log);
    /* Some SDK sends complete synchronously before RF_SEND returns. */
    log = tmpfile();
    assert(log && !cp_log_start(fileno(log), "BT-marker-sync-test"));
    reset();
    rf_attempted = rf_connected = 1;
    ((unsigned char *)rf_channel)[0x5c] = 1;
    bt_rfcomm_step();
    assert(sends == 1 && rf_done[0] && rf_send_rc[0] == 2 && !rf_fault);
    cp_log_stop();
    rewind(log);
    n = fread(text, 1, sizeof(text) - 1, log);
    text[n] = 0;
    submit = strstr(text, "bt_marker stage=submit");
    done = strstr(text, "bt_marker stage=complete");
    result = strstr(text, "bt_marker stage=result");
    assert(submit && done && result && submit < done && done < result);
    assert(strstr(done, "sent=1 done=1 send_rc=-1 status=0"));
    assert(strstr(result, "sent=1 done=1 send_rc=2"));
    fclose(log);
    reset();
}
static void trace_overflow_test(void) {
    unsigned i;
    unsigned char byte = 0;
    reset();
    for (i = 0; i < RF_TRACE_MAX; i++) {
        bt_rfcomm_record(RF_TX_TRACE, 0, NULL, 0);
    }
    assert(rf_trace_count == RF_TRACE_MAX && !rf_trace_overflow && !rf_fault);
    rf_attempted = rf_connected = 1;
    ((unsigned char *)rf_channel)[0x5c] = 1;
    /* A valid empty receive exercises the parser dispatch without truncating
     * a 64-bit host payload pointer into the firmware's 32-bit event ABI. */
    event(5, 0, NULL);
    assert(callback_feeds == 1 && rf_trace_overflow && rf_trace_dropped == 1);
    bt_rfcomm_step();
    assert(credits == 1 && !rf_fault && !rf_expired && !closes);
    assert(rf_trace_count == RF_TRACE_MAX && rf_trace_dropped > 1);
    {
        char report[65536], expected[64];
        size_t n;
        FILE *out = tmpfile();
        assert(out);
        rf_closed = 1;
        snprintf(expected, sizeof(expected), "rf_trace_dropped=%u\n", rf_trace_dropped);
        assert(!cp_log_start(fileno(out), "BT-report-test"));
        bt_rfcomm_report(NULL);
        cp_log_stop();
        rewind(out);
        n = fread(report, 1, sizeof(report) - 1, out);
        report[n] = 0;
        assert(strstr(report, "rf_trace_overflow=1\n") && strstr(report, expected));
        assert(strstr(report, "rf_fault=0\n"));
        fclose(out);
    }
    rf_trace_dropped = UINT_MAX;
    bt_rfcomm_record(RF_TX_TRACE, 0, NULL, 0);
    assert(rf_trace_dropped == UINT_MAX && !rf_fault);
    /* Invalid input is still fatal, including after diagnostic saturation. */
    bt_rfcomm_record(RF_TX_TRACE, 0, NULL, sizeof(byte));
    assert(rf_fault && rf_trace_dropped == UINT_MAX);

    reset();
    rf_trace_used = RF_TRACE_BYTES;
    bt_rfcomm_record(RF_TX_TRACE, 0, &byte, sizeof(byte));
    assert(!rf_trace_overflow && !rf_trace_dropped && !rf_fault);
    assert(rf_trace_count == 1); /* Shipping diagnostics retain metadata only. */
    bt_rfcomm_record(RF_TX_TRACE, 0, NULL, 0);
    assert(rf_trace_count == 2 && !rf_trace_dropped);

    reset();
    bt_rfcomm_record(RF_TX_TRACE, 0, NULL, sizeof(byte));
    assert(rf_fault && !rf_trace_overflow && !rf_trace_dropped);
}
static void link_test(void) {
    struct iap2_bt_link p, peer;
    unsigned i;
    iap2_bt_link_init(&p);
    iap2_bt_link_init(&peer);
    for (i = 0; i < 6; i++) {
        iap2_bt_link_feed(&p, iap2_bt_detection_marker + i, 1);
    }
    assert(p.core.detected && p.tx_size[1] == 23 && !iap2_bt_link_checksum(p.tx[1], 9));
    assert(!iap2_bt_link_checksum(p.tx[1] + 9, 14));
    p.core.syn_sent = 1;
    iap2_bt_link_feed(&peer, iap2_bt_detection_marker, 6);
    peer.tx[1][4] = 0xc0;
    peer.tx[1][5] = 7;
    peer.tx[1][6] = 99;
    peer.tx[1][8] = iap2_bt_link_checksum(peer.tx[1], 8);
    for (i = 0; i < 23; i++) {
        iap2_bt_link_feed(&p, peer.tx[1] + i, 1);
    }
    assert(!p.core.error && p.core.peer_syn && p.core.peer_ack && p.core.peer_sequence == 7 &&
           p.tx_size[2] == 9);
    assert(p.tx[2][6] == 7 && !iap2_bt_link_checksum(p.tx[2], 9));
    iap2_bt_link_feed(&p, peer.tx[1], 23);
    assert(!p.core.error); /* duplicate SYN, immutable ACK */
    for (i = 0; i < 23; i++) {
        struct iap2_bt_link bad;
        unsigned char bytes[23];
        memcpy(bytes, peer.tx[1], 23);
        bytes[i] ^= 1;
        iap2_bt_link_init(&bad);
        iap2_bt_link_feed(&bad, iap2_bt_detection_marker, 6);
        iap2_bt_link_feed(&bad, bytes, 23);
        assert(!bad.core.peer_syn);
    }
    iap2_bt_link_init(&p);
    iap2_bt_link_feed(&p, (const unsigned char *)"x", 1);
    assert(p.core.error);
    iap2_bt_link_init(&p);
    p.core.used = IAP2_BT_LINK_RX;
    iap2_bt_link_feed(&p, iap2_bt_detection_marker, 1);
    assert(p.core.error);
}
#ifdef BT_START_TRACE_TEST
static void start_trace_test(void) {
    FILE *log = tmpfile();
    assert(log && !cp_log_start(fileno(log), "BT-start-test"));
    reset();
    rf_connected = rf_attempted = 1;
    rf_sent[0] = rf_sent[1] = rf_sent[2] = 1;
    rf_done[0] = rf_done[1] = rf_done[2] = 1;
    rf_link.core.peer_length = IAP2_BT_LINK_TX_BYTES;
    rf_link.core.peer_syn = rf_link.core.peer_ack = rf_link.core.syn_sent = 1;
    rf_link.core.detected = 1;
    rf_link.core.rx_sequence = rf_link.core.peer_sequence = 7;
    bw_start_generation = 1;
    assert(iap2_core_queue_reply(&rf_link.core, IAP2_CONTROL_CARPLAY_START, NULL, 0, 0));
    bt_rfcomm_step(); /* Real adapter allocates, submits, synchronous SDK completion. */
    assert(rf_link.core.waiting && rf_link.core.waiting_submitted && sends == 1);
    assert(bw_start_tx_generation[RF_CONTROL_FIRST_SLOT] == 1 && bw_start_wait_generation == 1);
    /* Independent literal ACKs. Wrong ACK must not acknowledge Start; SDK
     * completion alone also leaves waiting set. Bypass only the firmware's
     * 32-bit event pointer representation on a 64-bit host. */
    static const unsigned char wrong_ack[] = {0xff, 0x5a, 0, 9, 0x40, 7, 99, 0, 0xf4};
    static const unsigned char ack[] = {0xff, 0x5a, 0, 9, 0x40, 7, 100, 0, 0xf3};
    test_callback_data = wrong_ack;
    test_callback_size = sizeof(wrong_ack);
    event(5, 0, NULL);
    assert(rf_link.core.waiting && bw_start_wait_generation == 1);
    bw_start_generation = 2; /* Late ACK retains its submitted generation. */
    test_callback_data = ack;
    test_callback_size = sizeof(ack);
    event(5, 0, NULL);
    assert(!rf_link.core.waiting && !bw_start_wait_generation);
    event(5, 0, NULL);                         /* Duplicate ACK produces no second completion. */
    assert(rf_rx_events == 3 && !rf_rx_bytes); /* Fixture events have zero SDK length. */
    test_callback_data = NULL;
    cp_log_stop();
    char bytes[4096] = {0};
    rewind(log);
    assert(fread(bytes, 1, sizeof(bytes) - 1, log) > 0);
    assert(strstr(bytes, "stage=start_sdk_submit mono_ms="));
    assert(strstr(bytes, "stage=start_sdk_complete mono_ms="));
    assert(strstr(bytes, "stage=start_sdk_result mono_ms="));
    const char *completed = strstr(bytes, "stage=start_transport_ack mono_ms=");
    assert(completed && strstr(completed, "si_generation=1 slot=3 sequence=100"));
    assert(!strstr(completed + 1, "stage=start_transport_ack"));
    assert(!strstr(bytes, "si_generation=2"));
    fclose(log);
}
#endif
static void open_retry_test(void) {
    reset();
    owned = 0;
    rf_attempted = 1;
    rf_open_rc = 19; /* Independent SDK literal, not errno. */
    assert(bt_rfcomm_retryable_open());
    owned = 1;
    assert(!bt_rfcomm_retryable_open());
    owned = 0;
    rf_connected = 1;
    assert(!bt_rfcomm_retryable_open());
    rf_connected = 0;
    rf_closed = 1;
    assert(!bt_rfcomm_retryable_open());
    rf_closed = 0;
    rf_fault = 1;
    assert(!bt_rfcomm_retryable_open());
    rf_fault = 0;
    rf_attempted = 0;
    assert(!bt_rfcomm_retryable_open());
    rf_attempted = 1;
    for (int status = 0; status < 256; ++status) {
        rf_open_rc = status;
        assert(bt_rfcomm_retryable_open() == (status == 19));
    }
    assert(!closes && !sends && !opens); /* Eligibility never mutates native ownership. */
}
int main(void) {
    static const unsigned char response[24] = {0,    0x15, 0x35, 0x13, 0x35, 0x11, 9, 0,
                                               4,    0x35, 0x0c, 0x35, 3,    0x19, 1, 0,
                                               0x35, 5,    0x19, 0,    3,    8,    1, 0};
    pthread_mutexattr_t attr;
    assert(!pthread_mutexattr_init(&attr));
    assert(!pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE));
    assert(!pthread_mutex_init(&test_mutex, &attr));
    pthread_mutexattr_destroy(&attr);
    open_retry_test();
    marker_diagnostics_test();
    trace_overflow_test();
    link_test();
#ifdef BT_START_TRACE_TEST
    start_trace_test();
#endif
    reset();
    {
        unsigned char address[6], out[1024], bad[6] = {'@', '@', 0, 6, 0x1d, 2};
        assert(bt_iap2_read_local_address(0, address));
        assert(!memcmp(address, "\x11\x22\x33\x44\x55\x66", 6));
        assert(!bt_iap2_build_identity(out, 10, auth_identity, sizeof(auth_identity), address));
        assert(!bt_iap2_build_identity(out, sizeof(out), bad, sizeof(bad), address));
        assert(!bt_iap2_build_identity(out, sizeof(out), rf_link.core.identity,
                                       rf_link.core.identity_size, address));
        assert(!memcmp(rf_link.core.identity + rf_link.core.identity_size - 6, address, 6));
        fake_local_unreadable = 1;
        assert(!bt_iap2_read_local_address(0, address));
        fake_local_unreadable = 0;
        memset(fake_local, 0, 6);
        assert(!bt_iap2_read_local_address(0, address));
        memset(fake_local, 255, 6);
        assert(!bt_iap2_read_local_address(0, address));
        memcpy(fake_local, "\x66\x55\x44\x33\x22\x11", 6);
        fake_local[0] ^= 1;
        bt_rfcomm_on_sdp(0x1000, response, 24);
        assert(rf_fault == 14 && !opens);
        fake_local[0] ^= 1;
        reset();
    }
    /* Diagnostic snapshots track native state immediately; no timed admission
     * gate may delay the preceding SDP query. RF_OPEN remains SDK-owned. */
    int observed_slot, observed_state;
    for (int state = 1; state <= 3; ++state) {
        fake_link_state = state;
        assert(bt_rfcomm_observe_link_state(0, 0x1000, &observed_slot, &observed_state));
        assert(observed_slot == 0 && observed_state == state);
    }
    assert(!opens && !sends);
    fake_link_state = -1;
    bt_rfcomm_on_sdp(0x1000, response, 24);
    assert(opens == 1 && rf_connected);
    bt_rfcomm_on_sdp(0x1000, response, 24);
    assert(opens == 1);
    bt_rfcomm_step();
    assert(sends == 1 && rf_done[0]);
    assert(!rf_rx_events && !rf_rx_bytes && rf_send_rc[0] == 2);
    iap2_bt_link_feed(&rf_link, iap2_bt_detection_marker, 6);
    bt_rfcomm_step();
    assert(sends == 2 && rf_done[1]);
    {
        unsigned char syn[23];
        memcpy(syn, rf_link.tx[1], 23);
        syn[4] = 0xc0;
        syn[5] = 7;
        syn[6] = 99;
        syn[8] = iap2_bt_link_checksum(syn, 8);
        iap2_bt_link_feed(&rf_link, syn, 23);
    }
    rf_credits = 2;
    bt_rfcomm_step();
    assert(sends == 3 && credits == 2 && !closes);
    {
        unsigned char frame[16] = {0};
        const unsigned char start[6] = {0x40, 0x40, 0, 6, 0x1d, 0};
        memcpy(frame + 9, start, 6);
        iap2_bt_link_encode_fixture_frame(frame, 16, 0x40, 99);
        frame[5] = 8;
        frame[7] = 10;
        frame[8] = iap2_bt_link_checksum(frame, 8);
        iap2_bt_link_feed(&rf_link, frame, 16);
        bt_rfcomm_step();
        assert(sends == 4 && rf_done[3] && rf_link.core.control_packets == 1 && !closes);
    }
    bt_rfcomm_cancel_generation();
    assert(closes == 1 && rf_closed && !rf_fault);
    {
        FILE *out = tmpfile();
        assert(out);
        assert(!cp_log_start(fileno(out), "BT-null-report-test"));
        bt_rfcomm_report(NULL);
        cp_log_stop();
        fclose(out);
    }
    /* Late open after worker timeout gets closed without sending. */
    reset();
    rf_attempted = 1;
    rf_expired = 1;
    ((unsigned char *)rf_channel)[0x5c] = 1;
    event(2, 0, NULL);
    assert(closes == 1 && sends == 0);
    /* Replaced/unowned table slot must never be disconnected. */
    reset();
    rf_attempted = 1;
    rf_expired = 1;
    owned = 0;
    ((unsigned char *)rf_channel)[0x5c] = 1;
    event(2, 0, NULL);
    assert(!closes);
    /* Timeout/abort prevents late SDP from creating a connection. */
    reset();
    rf_abort = 1;
    bt_rfcomm_on_sdp(0x1000, response, 24);
    assert(!opens);
    reset();
    bt_rfcomm_on_sdp(0x1000, response, 23);
    assert(!opens && rf_fault);
    reset();
    rf_attempted = 1;
    event(6, 0, rf_packets[0]);
    assert(rf_fault);
    reset();
    strcpy(ab_path, "/nonexistent/mfi-helper");
    rf_link.core.backend_request = 1;
    bt_rfcomm_auth_io();
    bt_rfcomm_auth_io();
    assert(rf_link.core.auth_stop == IAP2_CORE_ERROR_AUTH_BACKEND && rf_link.backend_error == 7 &&
           ab_errno == ENOENT);
    assert(!strcmp(ab_stage, "posix_spawn") && !ab_child_started);
    /* Old native callbacks cannot alter the new generation's channel/link. */
    reset();
    struct rf_native_generation replacement = {0};
    struct rf_native_generation *previous = rf_native;
    retired_channel = rf_channel;
    rf_native = &replacement;
    unsigned char late[16] = {6};
    bt_rfcomm_callback(retired_channel, late);
    assert(!rf_fault && !rf_closed && !rf_connected && !retired_closes);
    late[0] = 2;
    bt_rfcomm_callback(retired_channel, late);
    assert(retired_closes == 1 && !rf_fault && !rf_closed && !rf_connected);
    rf_native = previous;
    pthread_mutex_destroy(&test_mutex);
    return 0;
}
