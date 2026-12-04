#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_audio_service/microphone.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>
static void readable(int fd) {
    fd_set set;
    struct timeval timeout = {1, 0};
    FD_ZERO(&set);
    FD_SET(fd, &set);
    assert(select(fd + 1, &set, NULL, NULL, &timeout) == 1);
}
static void packet_vector(void) {
    struct wam_packetizer p = {0};
    unsigned char pcm[640], wire[652];
    const unsigned char header[] = {0x80, 0x64, 0xff, 0xff, 0xff, 0xff, 0xfe, 0xc0, 0, 0, 0, 0};
    for (unsigned i = 0; i < sizeof(pcm); i += 2) {
        pcm[i] = 0x34;
        pcm[i + 1] = 0x12;
    }
    p.sequence = 65535;
    p.timestamp = UINT32_MAX - 319u;
    assert(!wam_pcm_packet(&p, pcm, 638, wire, sizeof(wire)));
    assert(!wam_pcm_packet(&p, pcm, sizeof(pcm), wire, 651));
    assert(p.sequence == 65535 && p.timestamp == UINT32_MAX - 319u);
    assert(wam_pcm_packet(&p, pcm, sizeof(pcm), wire, sizeof(wire)) == 652);
    assert(!memcmp(wire, header, sizeof(header)));
    for (unsigned i = 12; i < sizeof(wire); i += 2) {
        assert(wire[i] == 0x12 && wire[i + 1] == 0x34);
    }
    assert(!p.sequence && !p.timestamp && !p.nonce);
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "wired-microphone-test"));
    packet_vector();
    int fd = socket(AF_INET6, SOCK_DGRAM, 0), peer = socket(AF_INET6, SOCK_DGRAM, 0);
    struct sockaddr_in6 local = {0}, phone = {0};
    socklen_t n = sizeof(local);
    local.sin6_family = AF_INET6;
    local.sin6_addr = in6addr_loopback;
    phone = local;
    assert(fd >= 0 && peer >= 0);
    assert(fcntl(fd, F_SETFL, O_NONBLOCK) > 0 && fcntl(peer, F_SETFL, O_NONBLOCK) > 0);
    assert(!bind(fd, (void *)&local, sizeof(local)) && !getsockname(fd, (void *)&local, &n));
    assert(!bind(peer, (void *)&phone, sizeof(phone)) && !getsockname(peer, (void *)&phone, &n));
    struct wai_pcm_configuration config = {0};
    struct cp_ip_address address;
    cp_ip_v6(&address, &phone);
    cp_ip_encode(config.peer, &address);
    config.format = 16;
    config.role = WAI_PCM_SPEECH;
    config.peer_data_port = ntohs(phone.sin6_port);
    struct microphone m;
    unsigned char wire[700];
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        assert(microphone_open_pcm(&m, &config, fd));
        assert(!m.pcm && !m.encoder && m.fd != fd);
        assert(microphone_start(&m, 100));
        for (unsigned tick = 100; tick < 120 && !m.packets; ++tick) {
            assert(microphone_tick(&m, tick));
        }
        assert(m.packets == 1 && m.samples == 320 && m.bytes == 652);
        struct sockaddr_in6 source;
        socklen_t source_n = sizeof(source);
        readable(peer);
        assert(recvfrom(peer, wire, sizeof(wire), 0, (void *)&source, &source_n) == 652);
        assert(source.sin6_port == local.sin6_port);
        const unsigned char first[] = {0x80, 0x64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        assert(!memcmp(wire, first, sizeof(first)));
        for (unsigned i = 12; i < 652; i += 2) {
            assert(wire[i] == 0x12 && wire[i + 1] == 0x34);
        }
        /* A healthy servicing delay discards stale capture, preserves the
         * socket/sequence and advances only RTP sampling time. Literal vector:
         * next due=120, now=450 => ceil(330/20)=17 missing 320-sample frames. */
        assert(microphone_tick(&m, 450) && m.recovering && m.recoveries == 1);
        uint64_t resumed_at = m.next_packet;
        for (unsigned tick = 0; tick < 10 && m.packets == 1; ++tick) {
            assert(microphone_tick(&m, resumed_at));
        }
        assert(!m.recovering && m.packets == 2 && m.skipped_frames == 17);
        readable(peer);
        assert(recv(peer, wire, sizeof(wire), 0) == 652);
        const unsigned char recovered[] = {0x80, 0x64, 0, 1, 0, 0, 0x16, 0x80, 0, 0, 0, 0};
        assert(!memcmp(wire, recovered, sizeof(recovered)));
        microphone_pause(&m);
        assert(!m.pcm && m.packetizer.sequence == 2 && m.packetizer.timestamp == 6080);
        assert(recv(peer, wire, sizeof(wire), 0) < 0 && errno == EAGAIN);
        assert(microphone_start(&m, 1000));
        for (unsigned tick = 1000; tick < 1020 && m.packets == 2; ++tick) {
            assert(microphone_tick(&m, tick));
        }
        readable(peer);
        assert(recv(peer, wire, sizeof(wire), 0) == 652);
        const unsigned char resumed[] = {0x80, 0x64, 0, 2, 0, 0, 0x17, 0xc0, 0, 0, 0, 0};
        assert(!memcmp(wire, resumed, sizeof(resumed)));
        microphone_close(&m);
        assert(m.fd == -1 && !m.samples && fcntl(fd, F_GETFL, 0) >= 0);
    }
    config.role = WAI_PCM_MEDIA;
    assert(!microphone_open_pcm(&m, &config, fd));
    microphone_close(&m);
    config.role = WAI_PCM_TELEPHONY;
    config.peer_data_port = 0;
    assert(!microphone_open_pcm(&m, &config, fd));
    microphone_close(&m);
    config.peer_data_port = ntohs(phone.sin6_port);
    assert(!setenv("WAI_TEST_PARAMS_FAIL", "1", 1));
    assert(microphone_open_pcm(&m, &config, fd) && !microphone_start(&m, 0));
    microphone_close(&m);
    assert(!unsetenv("WAI_TEST_PARAMS_FAIL"));
    close(peer);
    close(fd);
    cp_log_stop();
    return 0;
}
