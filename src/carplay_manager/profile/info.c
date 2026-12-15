#include "info.h"
#include "../input/knob_protocol.h"
#include "../input/playback_protocol.h"
#include "../airplay/playback.h"
#include "../../common/airplay/stream.h"
#include "../../common/carplay_geometry.h"
#include "../../common/wireless_audio/wireless_audio_codec.h"
#include "../../common/wireless_audio/buffered_audio.h"
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include "resources/info_payloads.h"
struct wi_builder {
    struct bp_writer *writer;
    const char *device_id, *bluetooth_id;
    unsigned cluster, main_buffered, playback_allowed;
    enum carplay_info_transport transport;
    const struct dm_configuration *config;
};
/* Intern profile leaves only; the generic writer preserves separate objects. */
static int wi_intern(struct bp_writer *w, int id) {
    unsigned i;
    size_t start, size;
    if (id < 0) {
        return id;
    }
    start = w->offsets[id];
    size = w->used - start;
    for (i = 0; i < (unsigned)id; ++i) {
        if (w->offsets[i + 1] - w->offsets[i] == size &&
            !memcmp(w->bytes + w->offsets[i], w->bytes + start, size)) {
            w->count--;
            w->used = start;
            return (int)i;
        }
    }
    return id;
}
static int wi_text(struct bp_writer *w, const char *s) {
    return wi_intern(w, bp_text(w, s));
}
/* Keep field names beside value references at each dictionary call site. */
struct wi_pair {
    const char *key;
    int value;
};
static int wi_object(struct bp_writer *w, const struct wi_pair *pairs, size_t count) {
    unsigned keys[BP_WRITER_MAX_OBJECTS], values[BP_WRITER_MAX_OBJECTS];
    size_t i;
    if (count > BP_WRITER_MAX_OBJECTS) {
        return -1;
    }
    for (i = 0; i < count; ++i) {
        int key;
        if (pairs[i].value < 0) {
            return -1;
        }
        key = wi_text(w, pairs[i].key);
        if (key < 0) {
            return -1;
        }
        keys[i] = (unsigned)key;
        values[i] = (unsigned)pairs[i].value;
    }
    return bp_object(w, keys, values, (unsigned)count);
}
static int wi_int(struct bp_writer *w, uint64_t n) {
    return wi_intern(w, bp_int(w, n));
}
int carplay_info_mac_valid(const char *s) {
    unsigned i;
    if (!s || strlen(s) != WI_MAC_TEXT_BYTES || !strcmp(s, "00:00:00:00:00:00")) {
        return 0;
    }
    for (i = 0; i < WI_MAC_TEXT_BYTES; ++i) {
        if (i % WI_MAC_GROUP_BYTES == WI_MAC_GROUP_BYTES - 1u ? s[i] != ':'
                                                              : !isxdigit((unsigned char)s[i])) {
            return 0;
        }
    }
    return 1;
}
int carplay_info_device_init(struct carplay_info_device *info,
                             const unsigned char mac[WI_MAC_BYTES]) {
    if (!info) {
        return 0;
    }
    memset(info, 0, sizeof(*info));
    if (!mac || (mac[0] & WI_MAC_MULTICAST_MASK)) {
        return 0;
    }
    unsigned nonzero = 0;
    for (unsigned i = 0; i < WI_MAC_BYTES; i++) {
        nonzero |= mac[i];
    }
    if (!nonzero) {
        return 0;
    }
    int n = snprintf(info->device, sizeof(info->device), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0],
                     mac[1], mac[2], mac[3], mac[4], mac[5]);
    return n == (int)sizeof(info->device) - 1;
}
uint64_t carplay_info_features(enum carplay_info_transport transport) {
    return transport == CARPLAY_INFO_WIRELESS ? WI_CARPLAY_FEATURES : WI_WIRED_FEATURES;
}
int carplay_info_feature_text(enum carplay_info_transport transport, char *out, size_t cap) {
    if (!out || !cap || (transport != CARPLAY_INFO_WIRED && transport != CARPLAY_INFO_WIRELESS)) {
        return 0;
    }
    uint64_t features = carplay_info_features(transport);
    int n = snprintf(out, cap, "0x%x,0x%x", (unsigned)(features & UINT32_MAX),
                     (unsigned)(features >> WI_BONJOUR_FEATURE_WORD_BITS));
    return n >= 0 && (size_t)n < cap;
}
/* Observed metadata; these values do not assert additional protocol support. */
#define WI_DISPLAY_MAX_FPS 30u
#define WI_VIEW_ORIGIN_X 0u
#define WI_VIEW_ORIGIN_Y 0u
#define WI_CLUSTER_HEIGHT_MM (63)
#define WI_CLUSTER_HEIGHT_PIXELS (455)
#define WI_CLUSTER_INITIAL_VIEW_AREA (0)
#define WI_CLUSTER_WIDTH_MM (200)
#define WI_CLUSTER_WIDTH_PIXELS (1440)
#define WI_HID_COUNTRY_CODE (9)
#define WI_HID_PRODUCT_ID (8216)
#define WI_HID_VENDOR_ID (6806)

static int wi_audio_format(struct wi_builder *b, unsigned stream_type, const char *role,
                           unsigned output_formats, unsigned input_formats) {
    struct bp_writer *w = b->writer;
    struct wi_pair pairs[5];
    unsigned count = 0;
    pairs[count++] = (struct wi_pair){WI_FIELD_TYPE, wi_int(w, stream_type)};
    if (role) {
        pairs[count++] = (struct wi_pair){WAC_FIELD_AUDIO_TYPE, wi_text(w, role)};
    }
    pairs[count++] = (struct wi_pair){WI_FIELD_AUDIO_OUTPUT_FORMATS, wi_int(w, output_formats)};
    if (input_formats) {
        pairs[count++] = (struct wi_pair){WI_FIELD_AUDIO_INPUT_FORMATS, wi_int(w, input_formats)};
    }
    if (stream_type == RX_STREAM_MAIN_BUFFERED_AUDIO) {
        unsigned index = (unsigned)wi_int(w, BAP_AAC_INDEX);
        pairs[count++] = (struct wi_pair){BAP_FIELD_EXTENDED, bp_array(w, &index, 1)};
    }
    return wi_object(w, pairs, count);
}
static int info_audioformats(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    if (b->transport == CARPLAY_INFO_WIRED) {
        /* The WLAN role rows for types 100/101, limited to the PCM formats
         * the wired service plays (user-approved item 13, 2026-11-08). */
        const unsigned stereo = WAC_FORMAT_PCM_S16_48000_STEREO;
        const unsigned mono = WAC_FORMAT_PCM_S16_16000_MONO;
        unsigned refs[] = {
            wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_COMPATIBILITY, stereo | mono,
                            mono),
            wi_audio_format(b, RX_STREAM_ALT_AUDIO, WAC_AUDIO_ROLE_COMPATIBILITY, mono, 0),
            wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_DEFAULT, stereo | mono, mono),
            wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_ALERT, mono, 0),
            wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_MEDIA, stereo, 0),
            wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_TELEPHONY, mono, mono),
            wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_SPEECH_RECOGNITION, mono, mono),
            wi_audio_format(b, RX_STREAM_ALT_AUDIO, WAC_AUDIO_ROLE_DEFAULT, mono, 0),
            /* Wired type-103 buffered media (2026-12-02): an admitted SETUP
             * opens the buffered lane on the USB IPv6 tuple, as on WLAN. */
            wi_audio_format(b, RX_STREAM_MAIN_BUFFERED_AUDIO, WAC_AUDIO_ROLE_MEDIA,
                            BAP_AAC_BOOTSTRAP_MASK, 0),
        };
        return bp_array(w, refs, sizeof(refs) / sizeof(refs[0]));
    }
    const unsigned pcm = WAC_FORMAT_REFERENCE_PCM_VOICE_MASK | WAC_FORMAT_REFERENCE_PCM_48000_MASK;
    const unsigned mono =
        WAC_FORMAT_REFERENCE_PCM_MONO_VOICE_MASK | WAC_FORMAT_REFERENCE_PCM_48000_MONO_MASK;
    const unsigned opus = WAC_FORMAT_REFERENCE_OPUS_MASK;
    /* DiPlay role rows; type103 uses the independently reviewed CarPlay
     * AAC-family bootstrap and extended AAC-LC/48-kHz stereo index. */
    unsigned refs[] = {
        wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_COMPATIBILITY, pcm, mono),
        wi_audio_format(b, RX_STREAM_ALT_AUDIO, WAC_AUDIO_ROLE_COMPATIBILITY, pcm, 0),
        wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_DEFAULT, pcm | opus, mono | opus),
        wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_ALERT, pcm | opus, 0),
        wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_MEDIA, pcm, 0),
        wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_TELEPHONY, mono | opus,
                        mono | opus),
        wi_audio_format(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_SPEECH_RECOGNITION, mono | opus,
                        mono | opus),
        wi_audio_format(b, RX_STREAM_ALT_AUDIO, WAC_AUDIO_ROLE_DEFAULT, pcm | opus, 0),
        wi_audio_format(b, RX_STREAM_MAIN_HIGH_AUDIO, WAC_AUDIO_ROLE_MEDIA,
                        WAC_FORMAT_REFERENCE_AAC_LC_48000, 0),
        wi_audio_format(b, RX_STREAM_MAIN_BUFFERED_AUDIO, WAC_AUDIO_ROLE_MEDIA,
                        BAP_AAC_BOOTSTRAP_MASK, 0),
    };
    return bp_array(w, refs, sizeof(refs) / sizeof(refs[0]));
}
static int wi_audio_latency(struct wi_builder *b, unsigned stream_type, const char *role,
                            unsigned input_micros, unsigned output_micros) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_TYPE, wi_int(w, stream_type)},
        {WI_FIELD_INPUT_LATENCY_MICROS, wi_int(w, input_micros)},
        {WI_FIELD_OUTPUT_LATENCY_MICROS, wi_int(w, output_micros)},
        {WAC_FIELD_AUDIO_TYPE, role ? wi_text(w, role) : -1},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]) - (role ? 0u : 1u));
}
static int info_audiolatencies(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    if (b->transport == CARPLAY_INFO_WIRED) {
        unsigned refs[] = {
            /* Same row layout as WLAN for types 100/101 (item 13). */
            wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, NULL, WI_WIRED_INPUT_LATENCY_MICROS,
                             WI_WIRED_OUTPUT_LATENCY_MICROS),
            wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_DEFAULT,
                             WI_WIRED_INPUT_LATENCY_MICROS, WI_WIRED_OUTPUT_LATENCY_MICROS),
            wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_MEDIA,
                             WI_WIRED_INPUT_LATENCY_MICROS, WI_WIRED_OUTPUT_LATENCY_MICROS),
            wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_TELEPHONY,
                             WI_WIRED_VOICE_INPUT_LATENCY_MICROS, WI_WIRED_OUTPUT_LATENCY_MICROS),
            wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_SPEECH_RECOGNITION,
                             WI_WIRED_VOICE_INPUT_LATENCY_MICROS, WI_WIRED_OUTPUT_LATENCY_MICROS),
            wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_ALERT,
                             WI_WIRED_INPUT_LATENCY_MICROS, WI_WIRED_OUTPUT_LATENCY_MICROS),
            wi_audio_latency(b, RX_STREAM_ALT_AUDIO, NULL, WI_WIRED_INPUT_LATENCY_MICROS,
                             WI_WIRED_OUTPUT_LATENCY_MICROS),
            wi_audio_latency(b, RX_STREAM_ALT_AUDIO, WAC_AUDIO_ROLE_DEFAULT,
                             WI_WIRED_INPUT_LATENCY_MICROS, WI_WIRED_OUTPUT_LATENCY_MICROS),
        };
        return bp_array(w, refs, sizeof(refs) / sizeof(refs[0]));
    }
    /* Exact pinned xcertplay layout, including type102/default (its format
     * row uses media). Zero is the reference value, not a HU measurement. */
    unsigned refs[] = {
        wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, NULL, WI_REFERENCE_AUDIO_LATENCY_MICROS,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_DEFAULT,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS, WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_MEDIA,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS, WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_TELEPHONY,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS, WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_SPEECH_RECOGNITION,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS, WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_MAIN_AUDIO, WAC_AUDIO_ROLE_ALERT,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS, WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_ALT_AUDIO, NULL, WI_REFERENCE_AUDIO_LATENCY_MICROS,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_ALT_AUDIO, WAC_AUDIO_ROLE_DEFAULT,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS, WI_REFERENCE_AUDIO_LATENCY_MICROS),
        wi_audio_latency(b, RX_STREAM_MAIN_HIGH_AUDIO, WAC_AUDIO_ROLE_DEFAULT,
                         WI_REFERENCE_AUDIO_LATENCY_MICROS, WI_REFERENCE_AUDIO_LATENCY_MICROS),
    };
    return bp_array(w, refs, sizeof(refs) / sizeof(refs[0]));
}
static int wi_cluster_display_adjacentviewareas(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    return bp_array(w, NULL, 0);
}
static int wi_cluster_display_viewareas_0_safearea(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_HEIGHT_PIXELS, wi_int(w, CP_FULL_SAFE_H)},
        {WI_FIELD_ORIGIN_XPIXELS, wi_int(w, CP_FULL_SAFE_X)},
        {WI_FIELD_ORIGIN_YPIXELS, wi_int(w, CP_FULL_SAFE_Y)},
        {WI_FIELD_WIDTH_PIXELS, wi_int(w, CP_FULL_SAFE_W)},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int wi_cluster_display_viewareas_0(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_HEIGHT_PIXELS, wi_int(w, CP_VIEW_H)},
        {WI_FIELD_ORIGIN_XPIXELS, wi_int(w, WI_VIEW_ORIGIN_X)},
        {WI_FIELD_ORIGIN_YPIXELS, wi_int(w, WI_VIEW_ORIGIN_Y)},
        {WI_FIELD_SAFE_AREA, wi_cluster_display_viewareas_0_safearea(b)},
        {WI_FIELD_WIDTH_PIXELS, wi_int(w, WI_CLUSTER_WIDTH_PIXELS)},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int wi_cluster_display_viewareas_1_safearea(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_HEIGHT_PIXELS, wi_int(w, CP_SMALL_SAFE_H)},
        {WI_FIELD_ORIGIN_XPIXELS, wi_int(w, CP_SMALL_SAFE_X)},
        {WI_FIELD_ORIGIN_YPIXELS, wi_int(w, CP_SMALL_SAFE_Y)},
        {WI_FIELD_WIDTH_PIXELS, wi_int(w, CP_SMALL_SAFE_W)},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int wi_cluster_display_viewareas_1(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_HEIGHT_PIXELS, wi_int(w, CP_VIEW_H)},
        {WI_FIELD_ORIGIN_XPIXELS, wi_int(w, WI_VIEW_ORIGIN_X)},
        {WI_FIELD_ORIGIN_YPIXELS, wi_int(w, WI_VIEW_ORIGIN_Y)},
        {WI_FIELD_SAFE_AREA, wi_cluster_display_viewareas_1_safearea(b)},
        {WI_FIELD_WIDTH_PIXELS, wi_int(w, WI_CLUSTER_WIDTH_PIXELS)},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int wi_cluster_display_viewareas_2_safearea(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_HEIGHT_PIXELS, wi_int(w, CP_CLASSIC_SAFE_H)},
        {WI_FIELD_ORIGIN_XPIXELS, wi_int(w, CP_CLASSIC_SAFE_X)},
        {WI_FIELD_ORIGIN_YPIXELS, wi_int(w, CP_CLASSIC_SAFE_Y)},
        {WI_FIELD_WIDTH_PIXELS, wi_int(w, CP_CLASSIC_SAFE_W)},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int wi_cluster_display_viewareas_2(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_HEIGHT_PIXELS, wi_int(w, CP_VIEW_H)},
        {WI_FIELD_ORIGIN_XPIXELS, wi_int(w, WI_VIEW_ORIGIN_X)},
        {WI_FIELD_ORIGIN_YPIXELS, wi_int(w, WI_VIEW_ORIGIN_Y)},
        {WI_FIELD_SAFE_AREA, wi_cluster_display_viewareas_2_safearea(b)},
        {WI_FIELD_WIDTH_PIXELS, wi_int(w, WI_CLUSTER_WIDTH_PIXELS)},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int wi_cluster_display_viewareas(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    unsigned refs[] = {wi_cluster_display_viewareas_0(b), wi_cluster_display_viewareas_1(b),
                       wi_cluster_display_viewareas_2(b)};
    return bp_array(w, refs, sizeof(refs) / sizeof(refs[0]));
}
static int wi_display(struct wi_builder *b, enum receiver_stream_type stream_type) {
    struct bp_writer *w = b->writer;
    /* Local dictionary capacity: eight common fields plus five cluster fields. */
    enum { COMMON_FIELDS = 8, CLUSTER_FIELDS = 5 };
    struct wi_pair pairs[COMMON_FIELDS + CLUSTER_FIELDS];
    size_t count = 0;
    const char *uuid;
    unsigned width_pixels, height_pixels, width_mm, height_mm;
    if (stream_type == RX_STREAM_SCREEN_CLUSTER) {
        uuid = WI_CLUSTER_UUID;
        width_pixels = WI_CLUSTER_WIDTH_PIXELS;
        height_pixels = WI_CLUSTER_HEIGHT_PIXELS;
        width_mm = WI_CLUSTER_WIDTH_MM;
        height_mm = WI_CLUSTER_HEIGHT_MM;
    } else {
        uuid = WI_MAIN_UUID;
        width_pixels = (unsigned)b->config->width;
        height_pixels = (unsigned)b->config->height;
        width_mm = (unsigned)b->config->physical_width;
        height_mm = (unsigned)b->config->physical_height;
    }
    pairs[count++] = (struct wi_pair){WI_FIELD_FEATURES, wi_int(w, WI_DISPLAY_FEATURE_KNOB)};
    pairs[count++] = (struct wi_pair){WI_FIELD_HEIGHT_PHYSICAL, wi_int(w, height_mm)};
    pairs[count++] = (struct wi_pair){WI_FIELD_HEIGHT_PIXELS, wi_int(w, height_pixels)};
    pairs[count++] = (struct wi_pair){WI_FIELD_MAX_FPS, wi_int(w, WI_DISPLAY_MAX_FPS)};
    pairs[count++] = (struct wi_pair){WI_FIELD_TYPE, wi_int(w, stream_type)};
    pairs[count++] = (struct wi_pair){WI_FIELD_UUID, wi_text(w, uuid)};
    pairs[count++] = (struct wi_pair){WI_FIELD_WIDTH_PHYSICAL, wi_int(w, width_mm)};
    pairs[count++] = (struct wi_pair){WI_FIELD_WIDTH_PIXELS, wi_int(w, width_pixels)};
    if (stream_type == RX_STREAM_SCREEN_CLUSTER) {
        pairs[count++] =
            (struct wi_pair){WI_FIELD_ADJACENT_VIEW_AREAS, wi_cluster_display_adjacentviewareas(b)};
        pairs[count++] =
            (struct wi_pair){WI_FIELD_INITIAL_URL, wi_text(w, "maps:/car/instrumentcluster/map")};
        pairs[count++] =
            (struct wi_pair){WI_FIELD_INITIAL_VIEW_AREA, wi_int(w, WI_CLUSTER_INITIAL_VIEW_AREA)};
        pairs[count++] =
            (struct wi_pair){WI_FIELD_PRIMARY_INPUT_DEVICE, wi_int(w, WI_INPUT_TOUCHPAD)};
        pairs[count++] = (struct wi_pair){WI_FIELD_VIEW_AREAS, wi_cluster_display_viewareas(b)};
    }
    return wi_object(w, pairs, count);
}
static int info_displays(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    unsigned refs[2];
    refs[0] = wi_display(b, RX_STREAM_SCREEN_MAIN);
    if (b->cluster) {
        refs[1] = wi_display(b, RX_STREAM_SCREEN_CLUSTER);
    }
    return bp_array(w, refs, b->cluster ? 2 : 1);
}
struct wi_hid_device {
    const char *name, *uuid;
    const unsigned char *descriptor;
    size_t descriptor_size;
};
static const struct wi_hid_device wi_hid_devices[] = {
    {
        .name = "Eso_Playback",
        .uuid = CPB_UUID,
        .descriptor = wi_hid_playback_descriptor,
        .descriptor_size = sizeof(wi_hid_playback_descriptor),
    },
    {
        .name = "Eso_Telephony",
        .uuid = "227df846-cf85-4a77-a0fa-bfd2449cfac0",
        .descriptor = wi_hid_telephony_descriptor,
        .descriptor_size = sizeof(wi_hid_telephony_descriptor),
    },
    {
        .name = "Eso_Knob",
        .uuid = CK_UUID,
        .descriptor = wi_hid_knob_descriptor,
        .descriptor_size = sizeof(wi_hid_knob_descriptor),
    },
    {
        .name = "Eso_TrackPad",
        .uuid = "36d98e7e-e3c7-45b3-816a-459741c39dbc",
        .descriptor = wi_hid_trackpad_descriptor,
        .descriptor_size = sizeof(wi_hid_trackpad_descriptor),
    },
};
static int info_hiddevice(struct wi_builder *b, const struct wi_hid_device *device) {
    struct bp_writer *w = b->writer;
    const struct wi_pair pairs[] = {
        {WI_FIELD_DISPLAY_UUID, wi_text(w, WI_MAIN_UUID)},
        {WI_FIELD_HID_COUNTRY_CODE, wi_int(w, WI_HID_COUNTRY_CODE)},
        {WI_FIELD_HID_DESCRIPTOR, bp_data(w, device->descriptor, device->descriptor_size)},
        {WI_FIELD_HID_PRODUCT_ID, wi_int(w, WI_HID_PRODUCT_ID)},
        {WI_FIELD_HID_VENDOR_ID, wi_int(w, WI_HID_VENDOR_ID)},
        {WI_FIELD_NAME, wi_text(w, device->name)},
        {WI_FIELD_UUID, wi_text(w, device->uuid)},
    };
    return wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int info_hiddevices(struct wi_builder *b) {
    unsigned refs[sizeof(wi_hid_devices) / sizeof(wi_hid_devices[0])];
    size_t count = 0;
    for (size_t i = 0; i < sizeof(refs) / sizeof(refs[0]); ++i) {
        /* USB playback and knob use AirPlay; telephony/touchpad have no sender. */
        if (b->transport == CARPLAY_INFO_WIRED && strcmp(wi_hid_devices[i].uuid, CK_UUID) &&
            strcmp(wi_hid_devices[i].uuid, CPB_UUID)) {
            continue;
        }
        refs[count++] = info_hiddevice(b, &wi_hid_devices[i]);
    }
    return bp_array(b->writer, refs, (unsigned)count);
}
static int info_modes(struct wi_builder *b) {
    /* Request the HMI's initial audio ownership as well as its screen ownership.
     * Stream preparation still requires the separate role-specific native ACK. */
    return dm_build_params(b->writer, &b->config->initial);
}
static int info_bluetooth(struct wi_builder *b) {
    if (!b->config->bluetooth_count) {
        unsigned ref = (unsigned)wi_text(b->writer, b->bluetooth_id);
        return bp_array(b->writer, &ref, 1);
    }
    unsigned refs[DM_CONFIG_BT_LIMIT];
    for (unsigned i = 0; i < b->config->bluetooth_count; i++) {
        refs[i] = (unsigned)wi_text(b->writer, b->config->bluetooth[i]);
    }
    return bp_array(b->writer, refs, b->config->bluetooth_count);
}
static int info_extendedfeatures(struct wi_builder *b) {
    unsigned refs[] = {
        (unsigned)wi_text(b->writer, WI_EXTENDED_FEATURE_VOCODER_INFO),
        (unsigned)wi_text(b->writer, WI_EXTENDED_FEATURE_ENHANCED_REQUEST_CAR_UI),
    };
    return bp_array(b->writer, refs, sizeof(refs) / sizeof(refs[0]));
}
/* Nine little-endian bytes form three complete Base64 groups. Keep the
 * transport's root features and Bonjour advertisement unchanged. */
static int video_features_ex(struct wi_builder *b) {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned char bits[AP_PLAYBACK_FEATURE_BIT_64 / 8 + 1] = {0};
    uint64_t legacy = carplay_info_features(b->transport) | AP_PLAYBACK_FEATURE_BIT_0;
    for (size_t i = 0; i < sizeof(legacy); ++i) {
        bits[i] = (unsigned char)(legacy >> (8 * i));
    }
    bits[AP_PLAYBACK_FEATURE_BIT_64 / 8] |= 1u << (AP_PLAYBACK_FEATURE_BIT_64 % 8);
    char encoded[sizeof(bits) / 3 * 4 + 1];
    size_t n = 0;
    for (size_t i = 0; i < sizeof(bits); i += 3) {
        unsigned group = (unsigned)bits[i] << 16 | (unsigned)bits[i + 1] << 8 | bits[i + 2];
        encoded[n++] = alphabet[group >> 18];
        encoded[n++] = alphabet[(group >> 12) & 63];
        encoded[n++] = alphabet[(group >> 6) & 63];
        encoded[n++] = alphabet[group & 63];
    }
    encoded[n] = 0;
    return wi_text(b->writer, encoded);
}
static int info_videoplayback(struct wi_builder *b) {
    /* Audio-only handoff releases the video item. No dedicated audio-only UI. */
    int unsupported = wi_intern(b->writer, bp_bool(b->writer, 0));
    const struct wi_pair capabilities[] = {
        {AP_PLAYBACK_OFFLINE_HLS, unsupported},   {AP_PLAYBACK_SHAREPLAY, unsupported},
        {AP_PLAYBACK_INTERSTITIALS, unsupported}, {AP_PLAYBACK_TIMELINE, unsupported},
        {AP_PLAYBACK_METRICS, unsupported},       {AP_PLAYBACK_AUDIO_ONLY_UI, unsupported},
        {AP_PLAYBACK_FPS_STOP, unsupported},
    };
    const struct wi_pair pairs[] = {
        {AP_PLAYBACK_INFO_ALLOWED, wi_intern(b->writer, bp_bool(b->writer, b->playback_allowed))},
        {AP_PLAYBACK_FEATURES_EX, video_features_ex(b)},
        {AP_PLAYBACK_CAPABILITIES,
         wi_object(b->writer, capabilities, sizeof(capabilities) / sizeof(capabilities[0]))},
    };
    return wi_object(b->writer, pairs, sizeof(pairs) / sizeof(pairs[0]));
}
static int info(struct wi_builder *b) {
    struct bp_writer *w = b->writer;
    enum { ROOT_FIELD_CAPACITY = 25 };
    struct wi_pair pairs[ROOT_FIELD_CAPACITY];
    size_t count = 0;
    int wireless = b->transport == CARPLAY_INFO_WIRELESS;
#define ADD_FIELD(key, value) pairs[count++] = (struct wi_pair){key, value}
    ADD_FIELD(WI_FIELD_AUDIO_FORMATS, info_audioformats(b));
    ADD_FIELD(WI_FIELD_AUDIO_LATENCIES, info_audiolatencies(b));
    if (b->main_buffered) {
        ADD_FIELD(WI_FIELD_MAIN_BUFFERED_INFO, wi_object(w, NULL, 0));
    }
    if (wireless) {
        ADD_FIELD(WI_FIELD_BLUETOOTH_IDS, info_bluetooth(b));
    }
    ADD_FIELD(WI_FIELD_DEVICE_ID, wi_text(w, b->device_id));
    ADD_FIELD(WI_FIELD_DISPLAYS, info_displays(b));
    ADD_FIELD(WI_FIELD_EXTENDED_FEATURES, info_extendedfeatures(b));
    ADD_FIELD(WI_FIELD_FEATURES, wi_int(w, carplay_info_features(b->transport)));
    ADD_FIELD(WI_FIELD_HID_DEVICES, info_hiddevices(b));
    ADD_FIELD(WI_FIELD_KEEP_ALIVE_LOW_POWER, bp_bool(w, 0));
    ADD_FIELD(WI_FIELD_KEEP_ALIVE_SEND_STATS_AS_BODY, bp_bool(w, 1));
    ADD_FIELD(WI_FIELD_LIMITED_UI, bp_bool(w, 0));
    ADD_FIELD(WI_FIELD_MAC_ADDRESS, wi_text(w, wireless ? "00:00:00:00:00:00" : b->device_id));
    ADD_FIELD(WI_FIELD_MANUFACTURER, wi_text(w, "HARMAN"));
    ADD_FIELD(WI_FIELD_MODEL, wi_text(w, WI_MODEL));
    ADD_FIELD(WI_FIELD_MODES, info_modes(b));
    ADD_FIELD(WI_FIELD_NAME, wi_text(w, b->config->name));
    ADD_FIELD(WI_FIELD_NIGHT_MODE, bp_bool(w, b->config->night));
    ADD_FIELD(WI_FIELD_OEM_ICON, bp_data(w, info_oemicon, sizeof(info_oemicon)));
    ADD_FIELD(WI_FIELD_OEM_ICON_LABEL, wi_text(w, "Audi MMI"));
    ADD_FIELD(WI_FIELD_OEM_ICON_VISIBLE, wi_text(w, "1"));
    ADD_FIELD(WI_FIELD_RIGHT_HAND_DRIVE, wi_text(w, b->config->right_hand_drive ? "1" : "0"));
    ADD_FIELD(WI_FIELD_SOURCE_VERSION, wi_text(w, WI_SOURCE_VERSION));
    ADD_FIELD(WI_FIELD_STATUS_FLAGS, wi_int(w, WI_STATUS_FLAGS));
    ADD_FIELD(AP_PLAYBACK_INFO, info_videoplayback(b));
#undef ADD_FIELD
    return wi_object(w, pairs, count);
}

int carplay_info_configuration_valid(const struct dm_configuration *config) {
    /* Shared renderer/HID descriptors are calibrated to this geometry. */
    return config && dm_config_validate(config) && config->width == DM_PRESET_1024_WIDTH &&
           config->height == DM_PRESET_1024_HEIGHT && !config->x_offset && !config->y_offset &&
           (config->input_features & DM_INPUT_KNOB);
}

int carplay_info_build_session(struct bp_writer *w, enum carplay_info_transport transport,
                               const char *device_id, const char *bluetooth_id, unsigned cluster,
                               const struct dm_configuration *config, unsigned main_buffered,
                               unsigned playback_allowed, size_t *size) {
    int root;
    struct wi_builder builder = {
        w, device_id, bluetooth_id, cluster, main_buffered, !!playback_allowed, transport, config};
    if (!w || !size || (transport != CARPLAY_INFO_WIRED && transport != CARPLAY_INFO_WIRELESS) ||
        !carplay_info_mac_valid(device_id)) {
        return 0;
    }
    if (!carplay_info_configuration_valid(config) ||
        (transport == CARPLAY_INFO_WIRELESS && !carplay_info_mac_valid(bluetooth_id))) {
        return 0;
    }
    bp_init(w);
    root = info(&builder);
    return root >= 0 && bp_finish(w, (unsigned)root, size);
}

int carplay_info_identity(struct bp_writer *w, const char *device_id, size_t *size) {
    if (!carplay_info_mac_valid(device_id)) {
        return 0;
    }
    bp_init(w);
    const struct wi_pair pairs[] = {
        {WI_FIELD_DEVICE_ID, wi_text(w, device_id)},
        {WI_FIELD_MAC_ADDRESS, wi_text(w, "00:00:00:00:00:00")},
    };
    int root = wi_object(w, pairs, sizeof(pairs) / sizeof(pairs[0]));
    return root >= 0 && bp_finish(w, (unsigned)root, size);
}

int carplay_info_build(struct bp_writer *w, enum carplay_info_transport transport,
                       const char *device_id, const char *bluetooth_id, unsigned cluster,
                       const struct dm_configuration *config, size_t *size) {
    return carplay_info_build_session(w, transport, device_id, bluetooth_id, cluster, config, 1, 0,
                                      size);
}
