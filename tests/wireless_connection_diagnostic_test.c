/* Real TCP reset and actual receiver IO; synthetic private markers never logged. */
#include "../src/carplay_manager/wlan/receiver.c"
#include <assert.h>
#include "wlan_platform_fixture.h"

int main(void) {
    struct receiver *r = calloc(1, sizeof(*r));
    struct sockaddr_in address;
    socklen_t length = sizeof(address);
    struct ap_http_request q = {0};
    struct linger reset = {1, 0};
    char received[1024], log[32768];
    const char *partial = "POST /PRIVATE_PATH_MARKER";
    FILE *capture = tmpfile();
    int listener, peer;
    assert(r && capture && !cp_log_start(fileno(capture), "CONNECTION_TEST"));
    receiver_fixture_host(r, 1);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    peer = socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0 && peer >= 0);
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(!bind(listener, (struct sockaddr *)&address, sizeof(address)));
    assert(!getsockname(listener, (struct sockaddr *)&address, &length));
    assert(!listen(listener, 1));
    assert(!connect(peer, (struct sockaddr *)&address, sizeof(address)));
    r->control.fd = accept(listener, NULL, NULL);
    r->event.fd = -1;
    assert(r->control.fd >= 0 && nonblock(r->control.fd));
    assert(read_channel(r, &r->control));
    assert(r->control.diagnostic.read_retries == 1 && !r->control.diagnostic.io_error);
    strcpy(q.method, "SETUP");
    strcpy(q.path, "rtsp://PRIVATE_SESSION_MARKER");
    strcpy(q.cseq, "42");
    channel_history_add(&r->control, &q, "request", 0, 0, 0);
    assert(response(&r->control, &q, AP_HTTP_RESPONSE_OK, NULL, NULL, 0));
    assert(!r->control.diagnostic.tx_bytes);
    assert(flush_channel(r, &r->control));
    assert(recv(peer, received, sizeof(received), 0) > 0);
    assert(r->control.diagnostic.tx_bytes > 0 && !r->control.tx_n);
    assert(send(peer, partial, strlen(partial), 0) == (ssize_t)strlen(partial));
    for (unsigned i = 0; !r->control.diagnostic.rx_bytes && i < 100; ++i) {
        struct timeval delay = {0, 1000};
        assert(read_channel(r, &r->control));
        select(0, NULL, NULL, NULL, &delay);
    }
    assert(r->control.diagnostic.rx_bytes == strlen(partial));
    assert(r->control.input_n == strlen(partial));
    assert(!setsockopt(peer, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset)));
    close(peer);
    for (unsigned i = 0; i < 100 && read_channel(r, &r->control); ++i) {
        struct timeval delay = {0, 1000};
        select(0, NULL, NULL, NULL, &delay);
    }
    assert(r->control.diagnostic.io_error == ECONNRESET);
    assert(!strcmp(r->control.diagnostic.failure, "peer_reset"));
    connection_failure_diagnostic(r, "control_read_failure");
    strcpy(q.cseq, "PRIVATE_CSEQ_MARKER");
    strcpy(q.method, "PRIVATE_METHOD_MARKER");
    strcpy(q.path, "/PRIVATE_PATH_MARKER");
    channel_history_add(&r->event, &q, "request", 0, 99, 0);
    assert(!r->event.diagnostic.recent[0].cseq_valid);
    assert(!strcmp(r->event.diagnostic.recent[0].method, "other"));
    strcpy(q.cseq, "4294967296");
    for (unsigned i = 0; i < CP_CHANNEL_HISTORY + 3; ++i) {
        channel_history_add(&r->event, &q, "request", 0, 99, 0);
    }
    assert(r->event.diagnostic.count == CP_CHANNEL_HISTORY);
    assert(!r->event.diagnostic.recent[0].cseq_valid);
    connection_failure_diagnostic(r, "history_bounds");
    channel_clear(&r->control);
    assert(!r->control.diagnostic.count && !r->control.diagnostic.rx_bytes);
    close(listener);
    cp_log_stop();
    rewind(capture);
    size_t bytes = fread(log, 1, sizeof(log) - 1, capture);
    log[bytes] = 0;
    assert(strstr(log, "failure=peer_reset"));
    assert(strstr(log, "kind=response_queued method=SETUP route=rtsp_session"));
    assert(strstr(log, "socket_written=1"));
    assert(strstr(log, "connection_audio slot=2 active=0"));
    assert(!strstr(log, "PRIVATE_"));
    fclose(capture);
    free(r);
    return 0;
}
