#include "iap2_subscriptions.h"
#include "../telephony/phone_lists.h"
#include "iap2_phone.h"
#include "iap2_now_playing.h"
#include "../../common/iap2/iap2_control_codec.h"
#include "../../common/iap2/route_guidance.h"
#include <string.h>
/* Encoder storage policy and unused table cell; neither is a wire tag. */
#define IAP2_CARPLAY_SUBSCRIPTION_CAPACITY_BYTES 64u
#define IAP2_CARPLAY_UNUSED_REQUEST_TAG 255u
size_t iap2_carplay_subscription(unsigned index, unsigned char *out, size_t cap) {
    static const unsigned ids[IAP2_CARPLAY_SUBSCRIPTION_COUNT] = {
        IAP2_MSG_START_NOW_PLAYING_UPDATES,    IAP2_MSG_START_POWER_UPDATES,
        IAP2_MSG_START_COMMUNICATIONS_UPDATES, IAP2_MSG_START_CALL_STATE_UPDATES,
        IAP2_MSG_START_ROUTE_GUIDANCE_UPDATES, IAP2_MSG_START_LIST_UPDATES};
    static const unsigned tags[3][6] = {
        {IAP2_POWER_EXTERNAL, IAP2_POWER_CHARGING, IAP2_POWER_LEVEL,
         IAP2_CARPLAY_UNUSED_REQUEST_TAG, IAP2_CARPLAY_UNUSED_REQUEST_TAG,
         IAP2_CARPLAY_UNUSED_REQUEST_TAG},
        {IAP2_COM_SIGNAL, IAP2_COM_REGISTRATION, IAP2_COM_AIRPLANE, IAP2_COM_CARRIER,
         IAP2_COM_CELLULAR, IAP2_CARPLAY_UNUSED_REQUEST_TAG},
        {IAP2_CALL_REMOTE, IAP2_CALL_NAME, IAP2_CALL_STATUS, IAP2_CALL_DIRECTION, IAP2_CALL_UUID,
         IAP2_CALL_DISCONNECT_REASON}};
    static const unsigned media_tags[] = {
        IAP2_NP_TITLE, IAP2_NP_DURATION_MS, IAP2_NP_ALBUM,           IAP2_NP_ARTIST,
        IAP2_NP_GENRE, IAP2_NP_COMPOSER,    IAP2_NP_ARTWORK_TRANSFER};
    static const unsigned playback_tags[] = {IAP2_NP_STATUS, IAP2_NP_ELAPSED_MS, IAP2_NP_SHUFFLE,
                                             IAP2_NP_REPEAT, IAP2_NP_APP};
    size_t n = IAP2_CONTROL_CSM_HEADER_BYTES;
    unsigned i;
    if (index == IAP2_CARPLAY_SUBSCRIPTION_LISTS) {
        return cm_phone_lists_start(out, cap);
    }
    if (index >= IAP2_CARPLAY_SUBSCRIPTION_COUNT ||
        cap < IAP2_CARPLAY_SUBSCRIPTION_CAPACITY_BYTES) {
        return 0;
    }
    if (index == IAP2_CARPLAY_SUBSCRIPTION_NOW_PLAYING) {
        const unsigned *groups[] = {media_tags, playback_tags};
        const unsigned counts[] = {sizeof(media_tags) / sizeof(media_tags[0]),
                                   sizeof(playback_tags) / sizeof(playback_tags[0])};
        for (unsigned group = IAP2_NP_MEDIA_GROUP; group <= IAP2_NP_PLAYBACK_GROUP; ++group) {
            unsigned bytes = IAP2_CONTROL_TLV_HEADER_BYTES * (counts[group] + 1);
            out[n++] = 0;
            out[n++] = (unsigned char)bytes;
            out[n++] = 0;
            out[n++] = (unsigned char)group;
            for (unsigned field = 0; field < counts[group]; ++field) {
                out[n++] = 0;
                out[n++] = IAP2_CONTROL_TLV_HEADER_BYTES;
                out[n++] = 0;
                out[n++] = (unsigned char)groups[group][field];
            }
        }
    }
    if (index == IAP2_CARPLAY_SUBSCRIPTION_ROUTE_GUIDANCE) {
        /* libesoiap2 0x5200 shape: component ID, then presence requests for
         * source name, source-supports-RG and exit info. */
        static const unsigned requests[] = {IAP2_RGD_START_SOURCE_NAME,
                                            IAP2_RGD_START_SOURCE_SUPPORTS_RG,
                                            IAP2_RGD_START_SUPPORTS_EXIT_INFO};
        out[n++] = 0;
        out[n++] = IAP2_CONTROL_TLV_HEADER_BYTES + IAP2_RGD_U16_BYTES;
        out[n++] = 0;
        out[n++] = IAP2_RGD_START_COMPONENT;
        out[n++] = (unsigned char)(IAP2_RGD_COMPONENT_IDENTIFIER >> 8);
        out[n++] = (unsigned char)IAP2_RGD_COMPONENT_IDENTIFIER;
        for (i = 0; i < sizeof(requests) / sizeof(requests[0]); i++) {
            out[n++] = 0;
            out[n++] = IAP2_CONTROL_TLV_HEADER_BYTES;
            out[n++] = 0;
            out[n++] = (unsigned char)requests[i];
        }
    } else if (index >= IAP2_CARPLAY_SUBSCRIPTION_POWER) {
        for (i = 0;
             i < sizeof(tags[0]) / sizeof(tags[0][0]) &&
             tags[index - IAP2_CARPLAY_SUBSCRIPTION_POWER][i] != IAP2_CARPLAY_UNUSED_REQUEST_TAG;
             i++) {
            out[n++] = 0;
            out[n++] = IAP2_CONTROL_TLV_HEADER_BYTES;
            out[n++] = 0;
            out[n++] = (unsigned char)tags[index - IAP2_CARPLAY_SUBSCRIPTION_POWER][i];
        }
    }
    memcpy(out, "@@", IAP2_CONTROL_CSM_MARKER_BYTES);
    out[IAP2_CONTROL_CSM_LENGTH_OFFSET] = (unsigned char)(n >> 8);
    out[IAP2_CONTROL_CSM_LENGTH_OFFSET + 1] = (unsigned char)n;
    out[IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET] = (unsigned char)(ids[index] >> 8);
    out[IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET + 1] = (unsigned char)ids[index];
    return n;
}
size_t iap2_carplay_route_guidance_stop(unsigned char *out, size_t cap) {
    size_t n = IAP2_CONTROL_CSM_HEADER_BYTES + IAP2_CONTROL_TLV_HEADER_BYTES + IAP2_RGD_U16_BYTES;
    if (!out || cap < n) {
        return 0;
    }
    memcpy(out, "@@", IAP2_CONTROL_CSM_MARKER_BYTES);
    out[IAP2_CONTROL_CSM_LENGTH_OFFSET] = 0;
    out[IAP2_CONTROL_CSM_LENGTH_OFFSET + 1] = (unsigned char)n;
    out[IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET] =
        (unsigned char)(IAP2_MSG_STOP_ROUTE_GUIDANCE_UPDATES >> 8);
    out[IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET + 1] =
        (unsigned char)IAP2_MSG_STOP_ROUTE_GUIDANCE_UPDATES;
    unsigned char *tlv = out + IAP2_CONTROL_CSM_HEADER_BYTES;
    tlv[0] = 0;
    tlv[1] = IAP2_CONTROL_TLV_HEADER_BYTES + IAP2_RGD_U16_BYTES;
    tlv[2] = 0;
    tlv[3] = IAP2_RGD_START_COMPONENT;
    tlv[4] = (unsigned char)(IAP2_RGD_COMPONENT_IDENTIFIER >> 8);
    tlv[5] = (unsigned char)IAP2_RGD_COMPONENT_IDENTIFIER;
    return n;
}
size_t iap2_carplay_subscription_stops(unsigned count, unsigned char *out, size_t cap) {
    static const unsigned ids[] = {
        IAP2_MSG_STOP_NOW_PLAYING_UPDATES,    IAP2_MSG_STOP_POWER_UPDATES,
        IAP2_MSG_STOP_COMMUNICATIONS_UPDATES, IAP2_MSG_STOP_CALL_STATE_UPDATES,
        IAP2_MSG_STOP_ROUTE_GUIDANCE_UPDATES, IAP2_MSG_STOP_LIST_UPDATES};
    if (!out || !count || count > IAP2_CARPLAY_SUBSCRIPTION_COUNT) {
        return 0;
    }
    size_t needed = count * IAP2_CONTROL_CSM_HEADER_BYTES;
    if (count > IAP2_CARPLAY_SUBSCRIPTION_ROUTE_GUIDANCE) {
        needed += IAP2_CONTROL_TLV_HEADER_BYTES + IAP2_RGD_U16_BYTES;
    }
    if (cap < needed) {
        return 0;
    }
    size_t n = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (i == IAP2_CARPLAY_SUBSCRIPTION_ROUTE_GUIDANCE) {
            n += iap2_carplay_route_guidance_stop(out + n, cap - n);
            continue;
        }
        memcpy(out + n, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES);
        out[n + IAP2_CONTROL_CSM_LENGTH_OFFSET] = 0;
        out[n + IAP2_CONTROL_CSM_LENGTH_OFFSET + 1] = IAP2_CONTROL_CSM_HEADER_BYTES;
        out[n + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET] = (unsigned char)(ids[i] >> 8);
        out[n + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET + 1] = (unsigned char)ids[i];
        n += IAP2_CONTROL_CSM_HEADER_BYTES;
    }
    return n;
}
