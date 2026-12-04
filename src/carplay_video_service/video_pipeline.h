#ifndef VS_VIDEO_PIPELINE_H
#define VS_VIDEO_PIPELINE_H
#include <stddef.h>
#include <stdint.h>
#include "../common/carplay_video/screen_protocol.h"
#include "apv_stream.h"
#include "../common/crypto/aes.h"
typedef struct {
    VSAPVStream *live;
    cp_aes_context aes;
    cp_aes_ctr_api api;
    unsigned codec, length_size;
    size_t config_extra;
    int encrypted, failed;
    unsigned pending_area;
    uint8_t area_timestamp[8];
    int area_pending;
    uint64_t decrypted, valid, invalid, skipped, unchecked;
} VSVideoPipeline;
void vs_secure_wipe(void *, size_t) __attribute__((visibility("hidden")));
int vs_video_pipeline_init(VSVideoPipeline *, const cp_aes_ctr_api *)
    __attribute__((visibility("hidden")));
void vs_video_pipeline_finish(VSVideoPipeline *) __attribute__((visibility("hidden")));
int vs_video_pipeline_message(void *, const uint8_t *, uint8_t *, size_t)
    __attribute__((visibility("hidden")));
/* Only for a payload already authenticated by the AEAD backend. */
int vs_video_pipeline_authenticated_message(void *, const uint8_t *, uint8_t *, size_t);
#endif
