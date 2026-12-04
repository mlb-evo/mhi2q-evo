#include "video_pipeline.h"
#include "view_area.h"
#include "media_log.h"
void vs_secure_wipe(void *p, size_t n) {
    volatile uint8_t *v = p;
    while (n--)
        *v++ = 0;
}
static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
/* Validate length-prefixed parameter sets without interpreting their bitstream. */
static int validate_parameter_sets(const uint8_t *p, size_t n, size_t *offset, unsigned count,
                                   unsigned type, unsigned codec) {
    while (count--) {
        size_t o = *offset;
        if (o > n || n - o < 2)
            return 0;
        size_t size = (size_t)p[o] << 8 | p[o + 1];
        o += 2;
        if (!size || size > n - o || (p[o] & CV_NAL_FORBIDDEN))
            return 0;
        if (codec == CV_CODEC_AVC) {
            if ((p[o] & CV_AVC_TYPE_MASK) != type)
                return 0;
        } else if (size < 2 || ((p[o] >> 1) & 63) != type || !(p[o + 1] & 7))
            return 0;
        *offset = o + size;
    }
    return 1;
}
static int parse_codec_config(VSVideoPipeline *v, const uint8_t *p, size_t n) {
    unsigned codec = CV_CODEC_AVC, width;
    /* Accept a raw AVC record or one complete avcC/hvcC box, never scan
     * arbitrary bytes for a coincidental marker. Unsupported containers fail. */
    if (n >= 8 && (!memcmp(p + 4, "avcC", 4) || !memcmp(p + 4, "hvcC", 4))) {
        if (be32(p) != n)
            return 0;
        codec = p[4] == 'h' ? CV_CODEC_HEVC : CV_CODEC_AVC;
        p += 8;
        n -= 8;
    }
    if (codec == CV_CODEC_AVC) {
        if (n < 7 || p[0] != 1 || (p[4] & 0xfc) != 0xfc || (p[5] & 0xe0) != 0xe0)
            return 0;
        width = (p[4] & 3) + 1;
        if (width == 3 || !(p[5] & 31))
            return 0;
        size_t o = 6;
        if (!validate_parameter_sets(p, n, &o, p[5] & 31, 7, 1) || o >= n)
            return 0;
        unsigned count = p[o++];
        if (!count || !validate_parameter_sets(p, n, &o, count, 8, 1))
            return 0;
        /* P5092 H264ConvertAVCCtoAnnexBHeader (0x76e88) consumes SPS/PPS
         * and returns the next pointer, without rejecting trailing metadata.
         * The live 40-byte config has 36 bytes of SPS/PPS framing plus
         * 02 00 00 00. Do not misinterpret that opaque suffix as a required
         * ISO high-profile extension with reserved bits set to one. */
        v->config_extra = n - o;
    } else {
        if (n < 23 || p[0] != 1)
            return 0;
        width = (p[21] & 3) + 1;
        if (width == 3)
            return 0;
        size_t o = 23;
        unsigned required = 0;
        for (unsigned i = 0; i < p[22]; ++i) {
            if (n - o < 3)
                return 0;
            unsigned type = p[o] & 63, count = (unsigned)p[o + 1] << 8 | p[o + 2];
            o += 3;
            if (!validate_parameter_sets(p, n, &o, count, type, 2))
                return 0;
            if (count && type >= 32 && type <= 34)
                required |= 1u << (type - 32);
        }
        if (o != n || required != 7)
            return 0;
    }
    v->codec = codec;
    v->length_size = width;
    return 1;
}
static int validate_frame(const VSVideoPipeline *v, const uint8_t *p, size_t n, int *idr) {
    size_t o = 0;
    int found_idr = 0;
    if (!v->codec || !v->length_size || !n)
        return 0;
    while (o < n) {
        if (n - o < v->length_size)
            return 0;
        uint32_t size = 0;
        for (unsigned i = 0; i < v->length_size; ++i)
            size = size << 8 | p[o++];
        if (!size || size > n - o || (p[o] & CV_NAL_FORBIDDEN))
            return 0;
        if (v->codec == CV_CODEC_AVC) {
            unsigned type = p[o] & CV_AVC_TYPE_MASK;
            if (!type || type > CV_AVC_SINGLE_NAL_MAX)
                return 0;
            found_idr |= type == CV_AVC_IDR;
        } else if (size < 2 || !(p[o + 1] & CV_HEVC_TEMPORAL_MASK)) {
            return 0;
        }
        o += size;
    }
    *idr = found_idr;
    return 1;
}
int vs_video_pipeline_init(VSVideoPipeline *v, const cp_aes_ctr_api *api) {
    memset(v, 0, sizeof(*v));
    if (!api) {
        return 0; /* Configuration-only diagnostics when key capture misses. */
    }
    if (!api->init || !api->update || !api->final)
        return -1;
    v->api.init = api->init;
    v->api.update = api->update;
    v->api.final = api->final;
    if (api->init(&v->aes, api->key, api->iv)) {
        vs_secure_wipe(v, sizeof(*v));
        return -1;
    }
    v->encrypted = 1;
    return 0;
}
void vs_video_pipeline_finish(VSVideoPipeline *v) {
    vs_apv_stream_close(v->live);
    if (v->encrypted)
        v->api.final(&v->aes);
    vs_secure_wipe(v, sizeof(*v));
}
static int process_screen_message(void *context, const uint8_t *header, uint8_t *body, size_t n,
                                  int authenticated) {
    VSVideoPipeline *v = context;
    if (header[CV_FRAME_KIND_OFFSET] == CV_FRAME_CONFIG) {
        v->codec = v->length_size = 0;
        v->config_extra = 0;
        int ok = parse_codec_config(v, body, n);
        unsigned area = ok && v->codec == CV_CODEC_AVC ? vs_view_area_width(header) : 0;
        v->pending_area = area;
        v->area_pending = 1;
        memcpy(v->area_timestamp, header + CV_FRAME_TIMESTAMP_OFFSET, CV_FRAME_TIMESTAMP_BYTES);
        /* Do not label queued/earlier pictures with a future config. */
        vs_apv_stream_set_view_width(v->live, 0);
        LOG_WARN("APALT", "view-area width=%u height=%u source=config", area, area ? 454u : 0u);
        if (ok && v->codec == CV_CODEC_AVC) {
            vs_apv_stream_set_config(v->live, body, n);
        } else {
            vs_apv_stream_close(v->live);
            v->live = NULL;
        }
        LOG_WARN("APALT", "codec-config valid=%d codec=%s nal-length=%u bytes=%u extra-bytes=%u",
                 ok,
                 v->codec == CV_CODEC_AVC    ? "h264"
                 : v->codec == CV_CODEC_HEVC ? "hevc"
                                             : "unknown",
                 v->length_size, (unsigned)n, (unsigned)v->config_extra);
    } else if (header[CV_FRAME_KIND_OFFSET] == CV_FRAME_VIDEO) {
        if (!v->encrypted && !authenticated) {
            ++v->skipped;
            return 0;
        }
        if (v->failed || (!authenticated && v->api.update(&v->aes, body, n, body))) {
            v->failed = 1;
            return -1;
        }
        ++v->decrypted;
        int idr;
        if (validate_frame(v, body, n, &idr)) {
            if (v->area_pending && !memcmp(v->area_timestamp, header + CV_FRAME_TIMESTAMP_OFFSET,
                                           CV_FRAME_TIMESTAMP_BYTES)) {
                vs_apv_stream_set_view_width(v->live, v->pending_area);
                v->area_pending = 0;
                LOG_WARN("APALT", "view-area matched width=%u frame=%llu", v->pending_area,
                         (unsigned long long)v->decrypted);
            }
            ++v->valid;
            if (v->codec == CV_CODEC_AVC && v->live) {
                vs_apv_stream_send_frame(v->live, body, n, idr);
            }
        } else {
            if (v->codec)
                ++v->invalid;
            else
                ++v->unchecked;
            vs_apv_stream_close(v->live);
            v->live = NULL;
        }
        if (v->decrypted == 1 || v->decrypted % 120 == 0)
            LOG_WARN("APALT",
                     "video-check decrypted=%llu nal-valid=%llu nal-invalid=%llu "
                     "nal-unchecked=%llu display-proof=decoder-log",
                     (unsigned long long)v->decrypted, (unsigned long long)v->valid,
                     (unsigned long long)v->invalid, (unsigned long long)v->unchecked);
    }
    return 0;
}

int vs_video_pipeline_message(void *context, const uint8_t *header, uint8_t *body, size_t n) {
    return process_screen_message(context, header, body, n, 0);
}
int vs_video_pipeline_authenticated_message(void *context, const uint8_t *header, uint8_t *body,
                                            size_t n) {
    return process_screen_message(context, header, body, n, 1);
}
