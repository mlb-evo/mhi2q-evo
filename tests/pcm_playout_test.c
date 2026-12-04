/* Shared production playout against the consuming P5092 driver model.
 * Synthetic PCM only; virtual time makes a twelve-minute run deterministic. */
#define PCM_MODEL_TEST
#include "wireless_audio_clocked_driver.c"
#include "../src/carplay_audio_service/pcm_playout.h"
#include "../src/carplay_audio_service/audio_session.h"
#include <arpa/inet.h>
#define TEST_PACKET_SAMPLES 360u
#define TEST_PACKET_BYTES (TEST_PACKET_SAMPLES * MODEL_FRAME_BYTES)
#define TEST_PACKET_NS UINT64_C(7500000)
#define TEST_MS_NS UINT64_C(1000000)
static void continuous(void) {
    struct pcm_playout m = {0};
    struct wac_packet packet = {0};
    const unsigned char bytes[TEST_PACKET_BYTES] = {0};
    uint64_t next = test_now;
    unsigned resets = 0;
    m.rate = MODEL_RATE;
    packet.samples = TEST_PACKET_SAMPLES;
    packet.bytes = sizeof(bytes);
    assert(pcm_output_open(&m.output, PCM_OUTPUT_MEDIA, 0x8000, 0));
    for (unsigned ms = 0; ms < 720000; ++ms) {
        m.now = test_now / TEST_MS_NS;
        if (ms == 650000) {
            assert(pcm_playout_reset(&m));
            ++resets;
        }
        if (test_now >= next) {
            assert(pcm_playout_enqueue(&m, bytes, sizeof(bytes), &packet) == 1);
            packet.timestamp += TEST_PACKET_SAMPLES;
            ++packet.nonce;
            /* Sender about 113 ppm slower than the model's consumer clock. */
            next += TEST_PACKET_NS + 848u;
        }
        assert(pcm_playout_tick(&m, m.now, 1));
        assert(m.count <= WAI_PCM_SLOTS);
        test_now += TEST_MS_NS;
    }
    assert(resets == 1 && m.output.pcm->processed > MODEL_RATE * MODEL_FRAME_BYTES);
    assert(!m.output.underrun_recoveries && !m.output.pcm->underruns);
    pcm_output_close(&m.output);
}
static void scheduling_gap(void) {
    struct pcm_playout m = {0};
    struct wac_packet packet = {0};
    const unsigned char bytes[TEST_PACKET_BYTES] = {0};
    uint64_t start = test_now, next = start;
    m.rate = MODEL_RATE;
    packet.samples = TEST_PACKET_SAMPLES;
    packet.bytes = sizeof(bytes);
    assert(pcm_output_open(&m.output, PCM_OUTPUT_MEDIA, 0x8000, 0));
    for (unsigned ms = 0; ms < 10000; ++ms) {
        m.now = test_now / TEST_MS_NS;
        if (ms >= 1000 && ms < 1240) { /* HU worker is not scheduled for 240 ms. */
            test_now += TEST_MS_NS;
            continue;
        }
        if (test_now >= next) {
            /* The receive side dropped the packets from the pause. Retain the
             * next packet across queue backpressure while silence fills the gap. */
            if (ms == 1240) {
                unsigned missing = (unsigned)((test_now - next) / TEST_PACKET_NS);
                packet.timestamp += missing * TEST_PACKET_SAMPLES;
                packet.nonce += missing;
                next += missing * TEST_PACKET_NS;
            }
            int rc = pcm_playout_enqueue(&m, bytes, sizeof(bytes), &packet);
            assert(rc >= 0);
            if (rc) {
                packet.timestamp += TEST_PACKET_SAMPLES;
                ++packet.nonce;
                next += TEST_PACKET_NS;
            }
        }
        assert(pcm_playout_tick(&m, m.now, 2));
        test_now += TEST_MS_NS;
    }
    assert(m.gap_samples && m.output.underrun_recoveries == 1);
    assert(m.output.pcm->underruns == 1 &&
           m.output.pcm->processed > MODEL_RATE * MODEL_FRAME_BYTES);
    pcm_output_close(&m.output);
}
static int reset_session_sink(void *context) {
    return pcm_playout_reset(context);
}
static void receive_and_play(unsigned burst) {
    struct pcm_playout m = {0};
    struct was_session *session = calloc(1, sizeof(*session));
    struct sockaddr_in local = {0};
    struct cp_ip_address peer;
    socklen_t size = sizeof(local);
    unsigned char wire[WAC_RTP_HEADER_BYTES + TEST_PACKET_BYTES] = {0};
    int receiver = socket(AF_INET, SOCK_DGRAM, 0), sender = socket(AF_INET, SOCK_DGRAM, 0);
    assert(receiver >= 0 && sender >= 0 && session);
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(!bind(receiver, (struct sockaddr *)&local, size));
    assert(!getsockname(receiver, (struct sockaddr *)&local, &size));
    cp_ip_v4(&peer, local.sin_addr.s_addr);
    m.rate = MODEL_RATE;
    assert(pcm_output_open(&m.output, PCM_OUTPUT_MEDIA, 0x8000, 0));
    assert(was_init_pcm(session, receiver, &peer, 0x8000, pcm_playout_enqueue, &m,
                        test_now / TEST_MS_NS));
    session->reset_sink = reset_session_sink;
    uint64_t next = test_now;
    uint32_t timestamp = 0;
    unsigned sequence = 0;
    wire[0] = 0x80;
    wire[1] = 0x60;
    wire[11] = 7;
    for (unsigned ms = 0; ms < 720000; ++ms) {
        m.now = test_now / TEST_MS_NS;
        if (test_now >= next) {
            for (unsigned batch = 0; batch < burst; ++batch) {
                wire[2] = (unsigned char)(sequence >> 8);
                wire[3] = (unsigned char)sequence;
                for (unsigned i = 0; i < 4; ++i) {
                    wire[4 + i] = (unsigned char)(timestamp >> (24 - i * 8));
                }
                assert(sendto(sender, wire, sizeof(wire), 0, (struct sockaddr *)&local, size) ==
                       (ssize_t)sizeof(wire));
                timestamp += TEST_PACKET_SAMPLES;
                ++sequence;
                next += TEST_PACKET_NS + 848u;
            }
        }
        /* Real receive queue and stale callback: source continues during a
         * 240-ms worker scheduling pause, matching the captured failure. */
        if (ms < 60000 || ms >= 60240) {
            assert(was_tick(session, m.now));
            assert(pcm_playout_tick(&m, m.now, 3));
        }
        test_now += TEST_MS_NS;
    }
    assert(session->rebuffers && session->error == WAS_OK);
    assert(session->queue_drops == 0);
    assert(!m.gap_samples && session->receive_backpressure);
    assert(m.output.pcm->underruns <= 1 && m.output.underrun_recoveries <= 1);
    assert(m.output.pcm->processed > UINT64_C(100000000));
    was_close(session);
    free(session);
    close(sender);
    pcm_output_close(&m.output);
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "PCM_PLAYOUT_TEST"));
    continuous();
    scheduling_gap();
    receive_and_play(1);
    receive_and_play(8);
    cp_log_puts("Shared PCM playout: 12 minutes, slow source, reset, timestamp gap and underrun "
                "recovery PASS");
    cp_log_stop();
    return 0;
}
