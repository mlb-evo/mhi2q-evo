#include "../src/hook_btstack/bt_connection_progress.h"
#include <assert.h>
#include <limits.h>
int main(void) {
    struct bt_connection_progress r;
    struct bt_connection_snapshot s;
    FILE *f = tmpfile();
    char text[8192];
    size_t n;
    assert(f && !cp_log_start(fileno(f), "BT-progress-test"));
    memset(&r, 0, sizeof(r));
    memset(&s, 0, sizeof(s));
    s.open_rc = 2;
    s.marker_sent = s.marker_done = 1;
    s.marker_rc = 2;
    s.rx_events = 2;
    s.rx_bytes = 6;
    s.attempted = 1;
    bt_connection_progress_emit(&r, &s, 1);
    bt_connection_progress_emit(&r, &s, 2);
    s.connected = s.detected = s.syn = s.ack = s.mfi = 1;
    bt_connection_progress_emit(&r, &s, 3);
    bt_connection_progress_emit(&r, &s, 5002);
    bt_connection_progress_emit(&r, &s, 5003);
    bt_connection_progress_busy(&r, 5004);
    bt_connection_progress_busy(&r, 5005);
    s.identified = s.authorized = 1;
    assert(!s.subscriptions);
    assert(!strcmp(bt_connection_progress_reason(&s), "phone_wifi_request"));
    s.wifi = 1;
    assert(!strcmp(bt_connection_progress_reason(&s), "phone_start_request"));
    s.carplay_seen = s.carplay_available = s.wireless_seen = 1;
    s.wireless_available = 0;
    s.info_bt_match = 2;
    s.failure = 7427;
    s.reject_count = 1;
    s.reject_tags[0] = 6;
    bt_connection_progress_emit(&r, &s, 5006);
    s.reject_count = UINT_MAX; /* Clamp output even if diagnostic count is corrupt. */
    for (unsigned i = 0; i < 32; ++i) {
        s.reject_tags[i] = UINT_MAX;
    }
    bt_connection_progress_emit(&r, &s, 5007);
    cp_log_stop();
    rewind(f);
    n = fread(text, 1, sizeof(text) - 1, f);
    text[n] = 0;
    assert(strstr(text, "wait=rfcomm_open") && strstr(text, "wait=identification_reply"));
    assert(strstr(text, "marker_sent=1 marker_done=1 marker_rc=2 rx_events=2 rx_bytes=6"));
    assert(strstr(text, "wait=sdk_mutex_busy") && strstr(text, "failure=7427") &&
           strstr(text, "rejects=6"));
    assert(strstr(
        text,
        "carplay_seen=1 carplay_available=1 wireless_seen=1 wireless_available=0 info_bt_match=2"));
    assert(strstr(text, "ms=1 wait=") && strstr(text, "ms=3 wait=") &&
           strstr(text, "ms=5003 wait=") && strstr(text, "ms=5004 wait="));
    assert(!strstr(text, "ms=2 wait=") && !strstr(text, "ms=5002 wait=") &&
           !strstr(text, "ms=5005 wait="));
    const char *full = strstr(text, "ms=5007 wait=");
    assert(full);
    const char *tags = strstr(full, "rejects=");
    assert(tags);
    tags += sizeof("rejects=") - 1;
    for (unsigned i = 0; i < 32; ++i) {
        assert(!strncmp(tags, "4294967295", 10));
        tags += 10;
        assert(*tags == (i == 31 ? ' ' : ','));
        ++tags;
    }
    assert(!strncmp(tags, "carplay_seen=1", sizeof("carplay_seen=1") - 1));
    assert(!cp_log_dropped());
    fclose(f);
    puts("Live progress: transitions, heartbeat throttling, busy mutex and rejection metadata "
         "passed");
    return 0;
}
