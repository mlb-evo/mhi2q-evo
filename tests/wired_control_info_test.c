/* Actual partial TX and owner revocation; no sockets or native SAP calls. */
#include "../src/carplay_manager/usb/airplay/control.h"
#include "../src/carplay_manager/airplay/playback.h"
#include "../src/common/async_log.h"
#include "wired_configuration_fixture.h"
#include <assert.h>
#include <string.h>
#include <unistd.h>
static struct usb_airplay_control c;
static struct cp_session session;
/* Each control session starts from a fresh session phase. */
static void control_lifetime(void) {
    memset(&session, 0, sizeof(session));
    c.session = &session;
}
static const unsigned char query[] = "GET /info RTSP/1.0\r\nCSeq: 17\r\nContent-Length: 0\r\n\r\n";
static void check_profile(const unsigned char *bytes, size_t size, unsigned expected_allowed) {
    struct ap_http_request response;
    struct bp_view v;
    unsigned object, count;
    uint64_t features;
    assert(ap_http_parse(bytes, size, &response) == 1);
    assert(response.body > 8192 && size <= AP_HTTP_MAX);
    assert(bp_open(&v, bytes + response.head, response.body));
    assert(bp_dict_count(&v, v.root, &count) && count == 24);
    assert(bp_dict(&v, v.root, WI_FIELD_MAIN_BUFFERED_INFO, &object));
    /* Permission is session state, independent of the frozen capability profile. */
    unsigned allowed;
    uint64_t allowed_value = 1;
    assert(bp_dict(&v, v.root, AP_PLAYBACK_INFO, &object) && bp_dict_count(&v, object, &count) &&
           count == 3 && bp_dict(&v, object, AP_PLAYBACK_INFO_ALLOWED, &allowed) &&
           bp_uint(&v, allowed, &allowed_value) && allowed_value == expected_allowed);
    unsigned mask, capabilities;
    const unsigned char *text;
    size_t length;
    assert(bp_dict(&v, object, AP_PLAYBACK_FEATURES_EX, &mask) &&
           bp_bytes(&v, mask, BP_ASCII_STRING, &text, &length) &&
           length == strlen("gQtERAEAAAAB") && !memcmp(text, "gQtERAEAAAAB", length));
    assert(bp_dict(&v, object, AP_PLAYBACK_CAPABILITIES, &capabilities) &&
           bp_dict_count(&v, capabilities, &count) && count == 7);
    assert(bp_dict(&v, v.root, WI_FIELD_FEATURES, &object));
    assert(bp_uint(&v, object, &features) && features == UINT64_C(0x144440b80));
    assert(bp_dict(&v, v.root, WI_FIELD_DISPLAYS, &object));
    assert(bp_array_count(&v, object, &count) && count == 2);
    assert(bp_dict(&v, v.root, WI_FIELD_HID_DEVICES, &object));
    assert(bp_array_count(&v, object, &count) && count == 2);
    assert(bp_dict(&v, v.root, WI_FIELD_AUDIO_FORMATS, &object));
    assert(!bp_dict(&v, v.root, WI_FIELD_BLUETOOTH_IDS, &object));
}
static int contains(const unsigned char *p, size_t n, const char *text) {
    size_t length = strlen(text);
    for (size_t i = 0; i + length <= n; ++i) {
        if (!memcmp(p + i, text, length)) {
            return 1;
        }
    }
    return 0;
}
static void auxiliary_partial_test(void) {
    const struct usb_airplay_control_owner owner = {1, 2, 1};
    const unsigned char mac[] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    const unsigned char requests[] =
        "OPTIONS * RTSP/1.0\r\nCSeq: 90\r\nContent-Length: 0\r\n\r\n"
        "GET_PARAMETER /session RTSP/1.0\r\nCSeq: 91\r\nContent-Length: 6\r\n\r\nname\r\n";
    struct carplay_info_device info;
    struct dm_configuration config = wired_configuration_fixture();
    assert(carplay_info_device_init(&info, mac));
    for (unsigned revoke = 0; revoke < 2; ++revoke) {
        usb_airplay_control_init(&c);
        control_lifetime();
        session.playback.allowed = revoke;
        assert(usb_airplay_control_open(&c, "/unused", owner, 100));
        assert(usb_airplay_control_set_device(&c, owner, &info, &config, 100));
        /* Auxiliary requests go to the session layer (the shared engine);
         * the control channel frames the replies and keeps the pipeline. */
        const struct ap_http_request *q;
        const unsigned char *body;
        assert(usb_airplay_control_feed(&c, owner, requests, sizeof(requests) - 1, 101));
        assert(usb_airplay_control_poll(&c, owner, 101) &&
               c.state == WIRED_CONTROL_SESSION_PENDING);
        assert(usb_airplay_control_session_request(&c, owner, &q, &body, 101) &&
               !strcmp(q->method, "OPTIONS"));
        assert(usb_airplay_control_session_reply(&c, owner, 200, NULL, NULL, 0, 101) &&
               c.state == WIRED_CONTROL_WAIT_AUTH);
        const unsigned char *p;
        size_t n;
        assert(usb_airplay_control_tx(&c, owner, 101, &p, &n));
        assert(contains(p, n,
                        "Public: SETUP, RECORD, TEARDOWN, OPTIONS, GET_PARAMETER, "
                        "SET_PARAMETER, POST, GET\r\n"));
        assert(usb_airplay_control_sent(&c, owner, 1, 102));
        /* The pipelined request is lent while the first reply is written. */
        assert(usb_airplay_control_poll(&c, owner, 102) &&
               c.state == WIRED_CONTROL_SESSION_PENDING);
        if (revoke) {
            struct usb_airplay_control_owner stale = owner;
            ++stale.control_epoch;
            assert(!usb_airplay_control_tx(&c, stale, 103, &p, &n) && !p && !n);
            assert(!cp_channel_pending(&c.channel) && !c.channel.input_n);
        } else {
            static const unsigned char name[] = "name: Wired host fixture\r\n";
            assert(usb_airplay_control_session_request(&c, owner, &q, &body, 104) &&
                   !strcmp(q->method, "GET_PARAMETER"));
            assert(usb_airplay_control_session_reply(&c, owner, 200, "text/parameters", name,
                                                     sizeof(name) - 1, 104) &&
                   c.state == WIRED_CONTROL_WAIT_AUTH);
            assert(usb_airplay_control_tx(&c, owner, 104, &p, &n));
            assert(contains(p, n, "CSeq: 90\r\n") && contains(p, n, "CSeq: 91\r\n"));
            assert(contains(p, n, "Content-Type: text/parameters\r\n"));
            assert(contains(p, n, "name: Wired host fixture\r\n"));
            assert(usb_airplay_control_sent(&c, owner, n, 105) &&
                   c.state == WIRED_CONTROL_WAIT_AUTH && !cp_channel_pending(&c.channel));
            assert(!c.session->record.delivered && !c.security.client.pid);
        }
        usb_airplay_control_stop(&c, 106);
        assert(usb_airplay_control_poll(&c, owner, 107));
    }
}
/* A reply the session layer deferred parks its request: later pipelined
 * requests proceed and the deferred reply follows them (WLAN rule). */
static void deferred_reply_test(void) {
    const struct usb_airplay_control_owner owner = {1, 2, 1};
    const unsigned char mac[] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    const unsigned char requests[] =
        "SETUP /stream RTSP/1.0\r\nCSeq: 30\r\nContent-Length: 0\r\n\r\n"
        "OPTIONS * RTSP/1.0\r\nCSeq: 31\r\nContent-Length: 0\r\n\r\n";
    struct carplay_info_device info;
    struct dm_configuration config = wired_configuration_fixture();
    const struct ap_http_request *q;
    const unsigned char *body, *p;
    size_t n;
    assert(carplay_info_device_init(&info, mac));
    usb_airplay_control_init(&c);
    control_lifetime();
    assert(usb_airplay_control_open(&c, "/unused", owner, 100));
    assert(usb_airplay_control_set_device(&c, owner, &info, &config, 100));
    assert(usb_airplay_control_feed(&c, owner, requests, sizeof(requests) - 1, 101));
    assert(usb_airplay_control_poll(&c, owner, 101) && c.state == WIRED_CONTROL_SESSION_PENDING);
    assert(usb_airplay_control_session_request(&c, owner, &q, &body, 101) &&
           !strcmp(q->cseq, "30"));
    assert(usb_airplay_control_session_defer(&c, owner, 101));
    assert(c.state == WIRED_CONTROL_WAIT_AUTH && c.have_deferred);
    assert(!strcmp(usb_airplay_control_reply_request(&c)->cseq, "30"));
    /* The next request proceeds while one is parked. */
    assert(usb_airplay_control_poll(&c, owner, 102) && c.state == WIRED_CONTROL_SESSION_PENDING);
    assert(usb_airplay_control_session_request(&c, owner, &q, &body, 102) &&
           !strcmp(q->cseq, "31"));
    assert(!strcmp(usb_airplay_control_reply_request(&c)->cseq, "31"));
    assert(usb_airplay_control_session_reply(&c, owner, 200, NULL, NULL, 0, 102) &&
           c.state == WIRED_CONTROL_WAIT_AUTH && !c.channel.input_n);
    assert(usb_airplay_control_session_reply(&c, owner, 200, NULL, NULL, 0, 103) &&
           !c.have_deferred && !usb_airplay_control_reply_request(&c));
    assert(usb_airplay_control_tx(&c, owner, 103, &p, &n));
    struct ap_http_request first, second;
    assert(ap_http_parse(p, n, &first) == 1 && !strcmp(first.cseq, "31"));
    assert(ap_http_parse(p + first.total, n - first.total, &second) == 1 &&
           !strcmp(second.cseq, "30") && first.total + second.total == n);
    /* No reply without a lent or parked request. */
    assert(!usb_airplay_control_session_reply(&c, owner, 200, NULL, NULL, 0, 104) &&
           c.state == WIRED_CONTROL_FAILED);
    usb_airplay_control_stop(&c, 105);
    assert(usb_airplay_control_poll(&c, owner, 106));
}
/* Newer generations reach /info until it is sent; later ones are deferred.
 * An incompatible generation before the freeze answers 503, as on WLAN. */
static void profile_freeze_test(void) {
    const struct usb_airplay_control_owner owner = {1, 2, 1};
    const unsigned char mac[] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    struct carplay_info_device info;
    struct dm_configuration config = wired_configuration_fixture(), next = config;
    const unsigned char *p;
    size_t n;
    assert(carplay_info_device_init(&info, mac));
    usb_airplay_control_init(&c);
    control_lifetime();
    assert(usb_airplay_control_open(&c, "/unused", owner, 100));
    assert(usb_airplay_control_set_device(&c, owner, &info, &config, 100));
    assert(usb_airplay_control_configure(&c, owner, &config, 1, 100));
    next.x_offset = 1;
    assert(usb_airplay_control_configure(&c, owner, &next, 2, 100));
    assert(c.profile_unavailable && c.session->profile.generation == 1);
    assert(usb_airplay_control_feed(&c, owner, query, sizeof(query) - 1, 101));
    assert(usb_airplay_control_poll(&c, owner, 101) && c.state == WIRED_CONTROL_WAIT_AUTH);
    assert(usb_airplay_control_tx(&c, owner, 101, &p, &n));
    assert(!memcmp(p, "RTSP/1.0 503 Error\r\n", 20) && !c.session->profile.frozen);
    assert(usb_airplay_control_sent(&c, owner, n, 102) && c.state == WIRED_CONTROL_WAIT_AUTH);
    next = config;
    strcpy(next.name, "Renamed");
    assert(usb_airplay_control_configure(&c, owner, &next, 3, 103));
    assert(!c.profile_unavailable && !strcmp(c.configuration.name, "Renamed"));
    assert(usb_airplay_control_feed(&c, owner, query, sizeof(query) - 1, 104));
    assert(usb_airplay_control_poll(&c, owner, 104) && c.state == WIRED_CONTROL_WAIT_AUTH &&
           cp_channel_pending(&c.channel));
    assert(c.session->profile.frozen);
    strcpy(next.name, "Too late");
    assert(usb_airplay_control_configure(&c, owner, &next, 4, 105));
    assert(!strcmp(c.configuration.name, "Renamed") && c.session->profile.deferred == 4);
    usb_airplay_control_stop(&c, 106);
    assert(usb_airplay_control_poll(&c, owner, 107));
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "wired_control_info_test"));
    auxiliary_partial_test();
    deferred_reply_test();
    profile_freeze_test();
    struct usb_airplay_control_owner owner = {1, 2, 1};
    struct carplay_info_device info;
    struct dm_configuration config = wired_configuration_fixture();
    const unsigned char mac[] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    assert(carplay_info_device_init(&info, mac));
    size_t bytes;
    assert(!carplay_info_build(&c.info_writer, CARPLAY_INFO_WIRED, info.device, NULL, 0, NULL,
                               &bytes));
    assert(carplay_info_build(&c.info_writer, CARPLAY_INFO_WIRED, info.device, NULL, 1, &config,
                              &bytes));
    for (unsigned revoke = 0; revoke < 2; revoke++) {
        config = wired_configuration_fixture();
        usb_airplay_control_init(&c);
        control_lifetime();
        session.playback.allowed = revoke;
        assert(usb_airplay_control_open(&c, "/not-used", owner, 100));
        assert(usb_airplay_control_set_device(&c, owner, &info, &config, 100));
        config.width = 1;
        assert(c.configuration.width == 1024);
        assert(usb_airplay_control_feed(&c, owner, query, sizeof(query) - 1, 101));
        assert(usb_airplay_control_feed(&c, owner, query, sizeof(query) - 1, 101));
        /* Both pipelined /info requests are answered at once. */
        assert(usb_airplay_control_poll(&c, owner, 101));
        assert(c.state == WIRED_CONTROL_WAIT_AUTH && !c.channel.input_n && !c.security.client.pid);
        const unsigned char *p;
        size_t n;
        assert(usb_airplay_control_tx(&c, owner, 101, &p, &n));
        assert(n > 1 && !memcmp(p, "RTSP/1.0 200 OK\r\nCSeq: 17\r\n", 27));
        check_profile(p, n, revoke);
        struct ap_http_request first;
        assert(ap_http_parse(p, n, &first) == 1 && first.total < n);
        check_profile(p + first.total, n - first.total, revoke);
        assert(usb_airplay_control_sent(&c, owner, 1, 102));
        if (revoke) {
            struct usb_airplay_control_owner stale = owner;
            stale.control_epoch++;
            assert(!usb_airplay_control_tx(&c, stale, 103, &p, &n) && !p && !n);
            assert(!cp_channel_pending(&c.channel) && !c.channel.input_n &&
                   c.state == WIRED_CONTROL_FAILED);
        } else {
            assert(usb_airplay_control_sent(&c, owner, n - 1, 103));
            assert(c.state == WIRED_CONTROL_WAIT_AUTH && !cp_channel_pending(&c.channel));
        }
        usb_airplay_control_stop(&c, 105);
        assert(!c.configuration.width && !c.configuration.name[0]);
        assert(usb_airplay_control_poll(&c, owner, 106));
        assert(c.state == WIRED_CONTROL_DETACHED);
    }
    usb_airplay_control_init(&c);
    control_lifetime();
    assert(usb_airplay_control_open(&c, "/not-used", owner, 100));
    assert(!usb_airplay_control_set_device(&c, owner, &info, &config, 100));
    assert(c.state == WIRED_CONTROL_FAILED && !cp_channel_pending(&c.channel) &&
           !c.configuration.width);
    usb_airplay_control_stop(&c, 105);
    assert(usb_airplay_control_poll(&c, owner, 106));
    unsigned char zero[WI_MAC_BYTES] = {0};
    assert(!carplay_info_device_init(&info, zero));
    zero[0] = 1;
    assert(!carplay_info_device_init(&info, zero));
    cp_log_stop();
    return 0;
}
