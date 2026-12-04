/* Deterministic self-check of the host model, independent of helper scheduling. */
#define PCM_MODEL_TEST
#include "wireless_audio_clocked_driver.c"
int main(void) {
    snd_pcm_t *p;
    snd_pcm_channel_status_t status = {0};
    unsigned char pcm[32768] = {0};
    assert(cp_log_start(STDERR_FILENO, "PCM-model-test") == 0);
    assert(snd_pcm_open_name(&p, "mpl5_dio_ent", SND_PCM_OPEN_PLAYBACK | SND_PCM_OPEN_NONBLOCK) ==
           0);
    assert(snd_pcm_plugin_prepare(p, SND_PCM_CHANNEL_PLAYBACK) == 0);
    assert(snd_pcm_plugin_write(p, pcm, 4096) == 4096);
    test_now += MODEL_NS_PER_SECOND;
    assert(snd_pcm_plugin_status(p, &status) == 0);
    assert(status.status == SND_PCM_STATUS_PREPARED && status.count == 3072);
    assert(p->processed == 0 && p->partial == 1024); /* FULL has not started. */
    assert(snd_pcm_plugin_write(p, pcm, sizeof(pcm)) == 29696);
    assert(p->queued == 30720 && p->partial == 3072 && p->accepted == 33792);
    assert(snd_pcm_plugin_write(p, pcm, 4) == 0 && errno == EAGAIN);
    test_now += UINT64_C(16000000);
    assert(snd_pcm_plugin_write(p, pcm, 4) == 4);
    assert(p->processed == 3072 && p->queued == 30720 && p->partial == 4);
    test_now += UINT64_C(160000000);
    assert(snd_pcm_plugin_write(p, pcm, 4) == 0 && errno == EIO);
    assert(p->processed == 33792 && p->underruns == 1);
    assert(snd_pcm_plugin_prepare(p, SND_PCM_CHANNEL_PLAYBACK) == 0);
    assert(p->recoveries == 1 && p->discarded == 4 && p->queued == 0 && p->partial == 0);
    assert(snd_pcm_plugin_flush(p, SND_PCM_CHANNEL_PLAYBACK) == 0);
    assert(snd_pcm_close(p) == 0);
    cp_log_puts("Clocked PCM model self-check: PASS\n");
    cp_log_stop();
    return 0;
}
