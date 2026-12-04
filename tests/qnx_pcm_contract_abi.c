/* Compile only against the ARM/QNX SDK, never against host behavioral stubs.
 * Literal offsets independently recovered from pinned P5092 CQNXSoundIF. */
#include <stddef.h>
#include <sys/asoundlib.h>
#define ABI_CHECK(name, expression) typedef char name[(expression) ? 1 : -1]
ABI_CHECK(params_bytes, sizeof(snd_pcm_channel_params_t) == 752);
ABI_CHECK(params_format, offsetof(snd_pcm_channel_params_t, format) == 24);
ABI_CHECK(params_encoding, offsetof(snd_pcm_channel_params_t, format.format) == 28);
ABI_CHECK(params_rate, offsetof(snd_pcm_channel_params_t, format.rate) == 32);
ABI_CHECK(params_voices, offsetof(snd_pcm_channel_params_t, format.voices) == 36);
ABI_CHECK(params_start, offsetof(snd_pcm_channel_params_t, start_mode) == 472);
ABI_CHECK(params_stop, offsetof(snd_pcm_channel_params_t, stop_mode) == 476);
ABI_CHECK(params_fragment, offsetof(snd_pcm_channel_params_t, buf.block.frag_size) == 488);
ABI_CHECK(params_min, offsetof(snd_pcm_channel_params_t, buf.block.frags_min) == 492);
ABI_CHECK(params_max, offsetof(snd_pcm_channel_params_t, buf.block.frags_max) == 496);
ABI_CHECK(params_mixer, offsetof(snd_pcm_channel_params_t, sw_mixer_subchn_name) == 624);
ABI_CHECK(disable_mmap, PLUGIN_DISABLE_MMAP == 2);
ABI_CHECK(disable_partial, PLUGIN_DISABLE_BUFFER_PARTIAL_BLOCKS == 1);
ABI_CHECK(start_full, SND_PCM_START_FULL == 2);
ABI_CHECK(stop_stop, SND_PCM_STOP_STOP == 1);
ABI_CHECK(setup_bytes, sizeof(snd_pcm_channel_setup_t) == 728);
ABI_CHECK(setup_fragment, offsetof(snd_pcm_channel_setup_t, buf.block.frag_size) == 456);
ABI_CHECK(setup_frags, offsetof(snd_pcm_channel_setup_t, buf.block.frags) == 460);
/* Exact unsigned return and mask types, checked by -Werror. */
unsigned int (*qnx_pcm_disable_contract)(snd_pcm_t *, unsigned int) = snd_pcm_plugin_set_disable;
