#ifndef CV_SCREEN_PROTOCOL_H
#define CV_SCREEN_PROTOCOL_H
/* AirPlay screen framing (shared by the USB and reference AEAD profiles). */
#define CV_FRAME_HEADER_BYTES 128u
#define CV_FRAME_VIDEO 0u
#define CV_FRAME_CONFIG 1u
#define CV_FRAME_KEEPALIVE 2u
#define CV_FRAME_IGNORE 4u
/* Named by saved P5092 printOpCode; consumed outside the video cipher. */
#define CV_FRAME_KEEPALIVE_WITH_BODY 5u
#define CV_FRAME_SIZE_OFFSET 0u
#define CV_FRAME_KIND_OFFSET 4u
#define CV_FRAME_FLAGS_OFFSET 5u
#define CV_FRAME_TIMESTAMP_OFFSET 8u
#define CV_FRAME_TIMESTAMP_BYTES 8u
#define CV_VIEW_FULL 0u
#define CV_VIEW_SMALL 1u
#define CV_VIEW_CLASSIC 2u
/* Receiver policy, not a declared protocol maximum. */
#define CV_FRAME_LIMIT (8u * 1024u * 1024u)
#define CV_CONFIG_LIMIT 65536u
/* Private APV1 stream and record headers. */
#define CV_APV_MAGIC "APV1\0\0\0\0"
#define CV_APV_HEADER_BYTES 8u
#define CV_APV_KIND_OFFSET 0u
#define CV_APV_AREA_OFFSET 1u
#define CV_APV_EXTENSION_OFFSET 3u
#define CV_APV_AREA_EXTENSION 1u
#define CV_APV_LENGTH_OFFSET 4u
#define CV_APV_LENGTH_BYTES 4u
#define CV_APV_VIDEO 0u
#define CV_APV_CONFIG 1u
/* AVC/HEVC NAL identifiers used by the video validators. */
#define CV_AVC_TYPE_MASK 0x1fu
#define CV_AVC_IDR 5u
#define CV_AVC_SPS 7u
#define CV_AVC_PPS 8u
#define CV_AVC_SINGLE_NAL_MAX 23u
#define CV_NAL_FORBIDDEN 0x80u
#define CV_HEVC_TYPE_MASK 0x3fu
#define CV_HEVC_TEMPORAL_MASK 7u
#define CV_CODEC_AVC 1u
#define CV_CODEC_HEVC 2u
#endif
