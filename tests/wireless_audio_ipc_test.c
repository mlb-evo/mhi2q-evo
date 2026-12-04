#include "../src/common/wireless_audio/audio_ipc.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
int main(void) {
    int pair[2], result, sent = 0;
    const char *operation;
    struct wai_message message, received;
    unsigned char oversized[sizeof(message) + 1];
    errno = 0;
    assert(!wai_configure(-1, &operation));
    assert(errno == EBADF && !strcmp(operation, "ipc_get_flags"));
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    assert(wai_nonblock(pair[0]) && wai_nonblock(pair[1]));
    /* Literal little-endian WAI v13 STATUS header, independent of wai_init.
     * Both supported hosts and QNX ARM use this private native layout. */
    const unsigned char literal[200] = {
        0x31, 0x49, 0x41, 0x57, 0x0d,        0,           0,           0,          0x03, 0,
        0,    0,    0,    0,    0,           0,           0x07,        0,          0,    0,
        0,    0,    0,    0,    [32] = 0xff, [33] = 0xff, [34] = 0xff, [35] = 0xff};
    assert(WAI_HEADER_BYTES == sizeof(literal) && WAI_CONFIG_BYTES == 112);
    assert(send(pair[0], literal, sizeof(literal), 0) == sizeof(literal));
    assert(wai_receive(pair[1], &received, 7) == 1 && received.op == WAI_STATUS && !received.size);
    /* Independent literal STARTED opcode and version, same header layout. */
    unsigned char started[sizeof(literal)];
    memcpy(started, literal, sizeof(literal));
    started[8] = 9;
    started[24] = 3;
    memset(started + 32, 0, 4);
    assert(send(pair[0], started, sizeof(started), 0) == sizeof(started));
    assert(wai_receive(pair[1], &received, 7) == 1 && received.op == WAI_STARTED &&
           received.stream_generation == 3 && received.lane == WAI_MAIN);
    unsigned char old_version[sizeof(literal)];
    memcpy(old_version, literal, sizeof(literal));
    old_version[4] = 10;
    assert(send(pair[0], old_version, sizeof(old_version), 0) == sizeof(old_version));
    assert(wai_receive(pair[1], &received, 7) == -1);
    /* Independent WAI v13 PCM opcode/payload, native little-endian header and
     * explicit scoped-address records. No wai_init or C struct encoder. */
    const unsigned char pcm_literal[280] = {
        [0] = 0x31,   [1] = 0x49,   [2] = 0x41,   [3] = 0x57,   [4] = 13,   [8] = 12,  [12] = 80,
        [16] = 7,     [24] = 11,    [201] = 0x80, [208] = 6,    [231] = 1,  [232] = 6, [255] = 1,
        [256] = 0x34, [257] = 0x12, [260] = 0x35, [261] = 0x12, [272] = 100};
    assert(WAI_PCM_CONFIG_BYTES == 80);
    assert(send(pair[0], pcm_literal, sizeof(pcm_literal), 0) == sizeof(pcm_literal));
    assert(wai_receive(pair[1], &received, 7) == 1 && received.op == WAI_CONFIGURE_PCM);
    struct wai_pcm_configuration pcm;
    struct cp_ip_address address;
    memcpy(&pcm, received.payload, sizeof(pcm));
    assert(pcm.format == WAC_FORMAT_PCM_S16_48000_STEREO && pcm.data_port == 4660 &&
           pcm.control_port == 4661);
    assert(cp_ip_decode(&address, pcm.bind) && address.version == CP_IP_V6 &&
           address.bytes[15] == 1);
    assert(pcm.role == WAI_PCM_MEDIA && !pcm.peer_data_port);
    unsigned char voice_literal[280];
    memcpy(voice_literal, pcm_literal, sizeof(voice_literal));
    voice_literal[200] = 16;
    voice_literal[201] = 0;
    voice_literal[264] = 3; /* SPEECH */
    voice_literal[268] = 0x34;
    voice_literal[269] = 0x12;
    assert(send(pair[0], voice_literal, sizeof(voice_literal), 0) == sizeof(voice_literal));
    assert(wai_receive(pair[1], &received, 7) == 1);
    memcpy(&pcm, received.payload, sizeof(pcm));
    assert(pcm.role == WAI_PCM_SPEECH && pcm.peer_data_port == 4660 && pcm.format == 16);
    assert(wai_pcm_geometry_valid(RX_STREAM_MAIN_AUDIO, pcm.format, pcm.role, pcm.peer_data_port));
    assert(!wai_pcm_geometry_valid(RX_STREAM_ALT_AUDIO, pcm.format, pcm.role, pcm.peer_data_port));
    assert(wai_difference(0x20, 0xfffffff0) == 48);
    assert(wai_difference(0xfffffff0, 0x20) == -48);
    wai_init(&message, WAI_CONFIGURE, 7);
    message.size = sizeof(message.payload);
    memset(message.payload, 0x42, sizeof(message.payload));
    assert(wai_send(pair[0], &message) == 1);
    assert(wai_receive(pair[1], &received, 8) == -1); /* stale generation */
    assert(wai_receive(pair[1], &received, 7) == 0);
    assert(send(pair[0], &message, WAI_HEADER_BYTES - 1, 0) == WAI_HEADER_BYTES - 1);
    assert(wai_receive(pair[1], &received, 7) == -1);
    memset(oversized, 0, sizeof(oversized));
    assert(send(pair[0], oversized, sizeof(oversized), 0) == sizeof(oversized));
    assert(wai_receive(pair[1], &received, 7) == -1);
    message.size++;
    assert(wai_send(pair[0], &message) == -1);
    message.size--;
    while ((result = wai_send(pair[0], &message)) == 1) {
        ++sent;
        assert(sent < 1024);
    }
    assert(result == 0 && sent > 0);
    for (int i = 0; i < sent; ++i) {
        assert(wai_receive(pair[1], &received, 7) == 1);
        assert(received.size == sizeof(received.payload) &&
               !memcmp(received.payload, message.payload, message.size));
    }
    assert(wai_receive(pair[1], &received, 7) == 0);
    close(pair[0]);
    close(pair[1]);
    puts(
        "IPC: generation, wrap, framing, oversize, bounded kernel backpressure, atomic retry PASS");
    return 0;
}
