/* Saved P5092 phone geometry, deterministic consumption and real PCM adapter. */
#define PCM_MODEL_TEST
#define PCM_MODEL_PHONE
#include "wireless_audio_clocked_driver.c"
#include "../src/carplay_audio_service/pcm_output.h"
#define PHONE_UNIT_BYTES 640u
#define PHONE_UNIT_NS UINT64_C(20000000)
static void feed(struct pcm_output *out, struct wac_packet *packet) {
    const unsigned char pcm[PHONE_UNIT_BYTES] = {0};
    assert(pcm_output_sink(out, pcm, sizeof(pcm), packet) == 1);
    ++packet->nonce;
}
int main(void) {
    struct pcm_output out;
    struct wac_packet packet = {0};
    assert(cp_log_start(STDERR_FILENO, "PHONE_MODEL") == 0);
    assert(pcm_output_open(&out, PCM_OUTPUT_PHONE, 0x10, 0));
    assert(out.fragment_bytes == 512 && out.buffer_bytes == 5120 && out.buffer_ms == 160);
    /* Reproduce old DATA startup: only 512 bytes reach the hardware. At 20 ms
     * the first 16-ms fragment is exhausted, leaving 128 plugin bytes. */
    out.pcm->start_mode = SND_PCM_START_DATA;
    feed(&out, &packet);
    test_now += PHONE_UNIT_NS;
    const unsigned char pcm[PHONE_UNIT_BYTES] = {0};
    assert(pcm_output_sink(&out, pcm, sizeof(pcm), &packet) == 0);
    assert(out.underrun_recoveries == 1 && out.driver_bytes == 640);
    pcm_output_close(&out);

    assert(pcm_output_open(&out, PCM_OUTPUT_PHONE, 0x10, 0));
    assert(out.pcm->start_mode == SND_PCM_START_FULL);
    for (unsigned i = 0; i < 100; ++i) {
        feed(&out, &packet);
        if (i < 7)
            assert(out.pcm->state == SND_PCM_STATUS_PREPARED && !out.pcm->processed);
        if (i == 7)
            assert(out.pcm->state == SND_PCM_STATUS_RUNNING && out.pcm->queued == 5120);
        test_now += PHONE_UNIT_NS;
    }
    assert(!out.underrun_recoveries && !out.pcm->underruns);
    /* A genuine long gap still recovers. Retry the retained packet, then
     * refill at 20-ms cadence; prepare must not start with one fragment. */
    test_now += UINT64_C(300000000);
    assert(pcm_output_sink(&out, pcm, sizeof(pcm), &packet) == 0);
    assert(out.underrun_recoveries == 1 && out.pcm->state == SND_PCM_STATUS_PREPARED);
    for (unsigned i = 0; i < 100; ++i) {
        feed(&out, &packet);
        if (i < 7)
            assert(out.pcm->state == SND_PCM_STATUS_PREPARED);
        test_now += PHONE_UNIT_NS;
    }
    assert(out.underrun_recoveries == 1 && !out.underrun_streak && out.pcm->underruns == 1);
    pcm_output_close(&out);
    cp_log_puts("Phone clocked PCM: DATA regression, FULL startup and reprepare refill PASS");
    cp_log_stop();
    return 0;
}
