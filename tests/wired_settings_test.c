/* Real IPv6 sockets with synthetic owner/SETUP; no MFi or HU access. */
#include "../src/carplay_manager/usb/airplay/settings.c"
#include <assert.h>
#include <arpa/inet.h>
#include <time.h>
static void tick(struct usb_airplay_settings *s) {
    struct timespec delay = {0, 1000000};
    usb_airplay_settings_tick(s, 7, 9);
    nanosleep(&delay, NULL);
}
int main(void) {
    alarm(10);
    assert(!cp_log_start(STDERR_FILENO, "wired_settings_test"));
    struct usb_airplay_settings s;
    struct sockaddr_in6 local = {0}, peer = {0};
    struct setup_stream stream = {0};
    struct ap_setup_descriptor d = {0};
    usb_airplay_settings_init(&s);
    local.sin6_family = peer.sin6_family = AF_INET6;
#ifdef __APPLE__
    local.sin6_len = peer.sin6_len = sizeof(local);
#endif
    assert(inet_pton(AF_INET6, "::1", &local.sin6_addr) == 1);
    assert(inet_pton(AF_INET6, "::2", &peer.sin6_addr) == 1);
    d.dictionary_valid = 1;
    d.type.integer = d.type.valid = 1;
    d.type.value = 130;
    d.client_uuid = (const unsigned char *)"BB493F61-A6B8-4769-8D74-80C23A9F71C4";
    d.client_uuid_size = 36;
    d.client_uuid_valid = 1;
    d.seed.integer = 1;
    d.seed.value = 12;
    assert(usb_airplay_settings_open(&s, &d, &stream) == 503);
    assert(usb_airplay_settings_configure(&s, &local, &peer, 7, 9));
    assert(usb_airplay_settings_open(&s, &d, &stream) == 200);
    int client = socket(AF_INET6, SOCK_STREAM, 0);
    assert(client >= 0);
    local.sin6_port = htons(stream.data_port);
    assert(!connect(client, (struct sockaddr *)&local, sizeof(local)));
    assert(flags(client));
    int rejected = 0;
    for (unsigned i = 0; i < 1000 && !rejected; ++i) {
        tick(&s);
        ssize_t n = recv(client, &stream, 1, 0);
        rejected = n == 0;
        assert(n == 0 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)));
    }
    assert(rejected && s.active && s.listener >= 0 && s.fd < 0);
    close(client);
    usb_airplay_settings_tick(&s, 8, 9);
    assert(!s.configured && !s.active && s.listener < 0 && s.fd < 0);
    assert(usb_airplay_settings_open(&s, &d, &stream) == 503);
    peer = local;
    assert(usb_airplay_settings_configure(&s, &local, &peer, 7, 9));
    assert(usb_airplay_settings_open(&s, &d, &stream) == 200);
    client = socket(AF_INET6, SOCK_STREAM, 0);
    assert(client >= 0);
    local.sin6_port = htons(stream.data_port);
    assert(!connect(client, (struct sockaddr *)&local, sizeof(local)));
    for (unsigned i = 0; i < 1000 && s.fd < 0; ++i) {
        tick(&s);
    }
    assert(s.fd >= 0 && s.listener < 0);
    usb_airplay_settings_tick(&s, 7, 10); /* A control epoch revokes this socket too. */
    assert(!s.configured && !s.active && s.fd < 0 && recv(client, &stream, 1, 0) == 0);
    close(client);
    assert(inet_pton(AF_INET6, "fe80::1", &s.peer.sin6_addr) == 1);
    s.peer.sin6_family = AF_INET6;
    s.peer.sin6_scope_id = 7;
    peer = s.peer;
    assert(same_peer(&s, &peer));
    peer.sin6_scope_id = 8;
    assert(!same_peer(&s, &peer));
    usb_airplay_settings_stop(&s);
    cp_log_stop();
    return 0;
}
