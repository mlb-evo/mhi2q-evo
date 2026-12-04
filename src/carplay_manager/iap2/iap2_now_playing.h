#ifndef IAP2_NOW_PLAYING_H
#define IAP2_NOW_PLAYING_H
#include "../../common/iap2/iap2_messages.h"
#include "../../common/iap2/iap2_control_codec.h"
#include <stdint.h>
/* Application text bound, including NUL; DSI time values are signed int32. */
#define IAP2_NP_TEXT_BYTES 256u
#define IAP2_NP_MAX_TIME_MS INT32_MAX
#define IAP2_NP_REJECTION_LOG_LIMIT 8u
#define IAP2_NP_PRESENT(tag) (1u << (tag))
enum iap2_np_group { IAP2_NP_MEDIA_GROUP = 0, IAP2_NP_PLAYBACK_GROUP = 1 };
enum iap2_np_media_field {
    IAP2_NP_TITLE = 1,
    IAP2_NP_DURATION_MS = 4,
    IAP2_NP_ALBUM = 6,
    IAP2_NP_ARTIST = 12,
    IAP2_NP_GENRE = 16,
    IAP2_NP_COMPOSER = 18,
    IAP2_NP_ARTWORK_TRANSFER = 26
};
enum iap2_np_playback_field {
    IAP2_NP_STATUS = 0,
    IAP2_NP_ELAPSED_MS = 1,
    IAP2_NP_SHUFFLE = 5,
    IAP2_NP_REPEAT = 6,
    IAP2_NP_APP = 7
};
enum iap2_np_status {
    IAP2_NP_STOPPED = 0,
    IAP2_NP_PLAYING = 1,
    IAP2_NP_PAUSED = 2,
    IAP2_NP_SEEK_FORWARD = 3,
    IAP2_NP_SEEK_BACKWARD = 4
};
enum iap2_np_shuffle { IAP2_NP_SHUFFLE_OFF, IAP2_NP_SHUFFLE_SONGS, IAP2_NP_SHUFFLE_ALBUMS };
enum iap2_np_repeat { IAP2_NP_REPEAT_OFF, IAP2_NP_REPEAT_ONE, IAP2_NP_REPEAT_ALL };
enum iap2_np_attribute {
    IAP2_NP_TRACK,
    IAP2_NP_PLAYBACK,
    IAP2_NP_POSITION,
    IAP2_NP_ATTRIBUTE_COUNT
};
struct iap2_np_track {
    unsigned present, duration_ms;
    char title[IAP2_NP_TEXT_BYTES], album[IAP2_NP_TEXT_BYTES], artist[IAP2_NP_TEXT_BYTES];
    char genre[IAP2_NP_TEXT_BYTES], composer[IAP2_NP_TEXT_BYTES];
};
struct iap2_np_playback {
    unsigned present, status, shuffle, repeat;
    char app[IAP2_NP_TEXT_BYTES];
};
struct iap2_np_position {
    unsigned present, elapsed_ms;
};
struct iap2_now_playing_state {
    struct iap2_np_track track;
    struct iap2_np_playback playback;
    struct iap2_np_position position;
    uint64_t revisions[IAP2_NP_ATTRIBUTE_COUNT];
};
/* Decode one whole update atomically. Unknown TLVs are ignored; malformed
 * known fields/groups reject the entire CSM. Fields absent from a later
 * update retain their last value, per the Now Playing contract. */
int iap2_now_playing_decode(const unsigned char *, size_t, struct iap2_now_playing_state *);
/* Decodes and merges a message into the accumulated state. */
int iap2_now_playing_apply_message(struct iap2_now_playing_state *, const unsigned char *, size_t);
int iap2_now_playing_valid(const struct iap2_now_playing_state *, unsigned attribute);
#endif
