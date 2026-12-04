#include "iap2_now_playing.h"
#include "../../common/utf8.h"
#include <string.h>
static unsigned np_read16(const unsigned char *p) {
    return ((unsigned)p[0] << 8) | p[1];
}
static int np_text(const unsigned char *p, size_t n, char *out) {
    if (!n || n > IAP2_NP_TEXT_BYTES || p[n - 1] || memchr(p, 0, n - 1) ||
        !wcp_utf8_valid(p, n - 1))
        return 0;
    memcpy(out, p, n);
    return 1;
}
static int np_time(const unsigned char *p, size_t n, unsigned *out) {
    if (n != sizeof(uint32_t))
        return 0;
    uint32_t value = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    if (value > IAP2_NP_MAX_TIME_MS)
        return 0;
    *out = value;
    return 1;
}
static int np_group(const unsigned char *p, size_t n, unsigned group,
                    struct iap2_now_playing_state *out) {
    unsigned seen = 0;
    while (n) {
        if (n < IAP2_CONTROL_TLV_HEADER_BYTES)
            return 0;
        unsigned length = np_read16(p), tag = np_read16(p + IAP2_CONTROL_TLV_TAG_OFFSET);
        if (length < IAP2_CONTROL_TLV_HEADER_BYTES || length > n)
            return 0;
        const unsigned char *value = p + IAP2_CONTROL_TLV_HEADER_BYTES;
        size_t bytes = length - IAP2_CONTROL_TLV_HEADER_BYTES;
        char *text = NULL;
        unsigned *scalar = NULL, max = 0, bit = 0;
        int time = 0;
        if (group == IAP2_NP_MEDIA_GROUP) {
            switch (tag) {
            case IAP2_NP_TITLE:
                text = out->track.title;
                break;
            case IAP2_NP_ALBUM:
                text = out->track.album;
                break;
            case IAP2_NP_ARTIST:
                text = out->track.artist;
                break;
            case IAP2_NP_GENRE:
                text = out->track.genre;
                break;
            case IAP2_NP_COMPOSER:
                text = out->track.composer;
                break;
            case IAP2_NP_DURATION_MS:
                scalar = &out->track.duration_ms;
                time = 1;
                break;
            }
        } else {
            switch (tag) {
            case IAP2_NP_STATUS:
                scalar = &out->playback.status;
                max = IAP2_NP_SEEK_BACKWARD;
                break;
            case IAP2_NP_SHUFFLE:
                scalar = &out->playback.shuffle;
                max = IAP2_NP_SHUFFLE_ALBUMS;
                break;
            case IAP2_NP_REPEAT:
                scalar = &out->playback.repeat;
                max = IAP2_NP_REPEAT_ALL;
                break;
            case IAP2_NP_APP:
                text = out->playback.app;
                break;
            case IAP2_NP_ELAPSED_MS:
                scalar = &out->position.elapsed_ms;
                time = 1;
                break;
            }
        }
        if (text || scalar) {
            bit = IAP2_NP_PRESENT(tag);
            if (seen & bit)
                return 0;
            seen |= bit;
            if (text ? !np_text(value, bytes, text)
                     : (time ? !np_time(value, bytes, scalar)
                             : (bytes != sizeof(unsigned char) || value[0] > max)))
                return 0;
            if (scalar && !time)
                *scalar = value[0];
            if (group == IAP2_NP_MEDIA_GROUP)
                out->track.present |= bit;
            else if (tag == IAP2_NP_ELAPSED_MS)
                out->position.present = 1;
            else
                out->playback.present |= bit;
        }
        p += length;
        n -= length;
    }
    return 1;
}
int iap2_now_playing_decode(const unsigned char *p, size_t n, struct iap2_now_playing_state *out) {
    struct iap2_now_playing_state value;
    unsigned seen = 0;
    memset(out, 0, sizeof(*out));
    memset(&value, 0, sizeof(value));
    if (!p && n)
        return 0;
    while (n) {
        if (n < IAP2_CONTROL_TLV_HEADER_BYTES)
            return 0;
        unsigned length = np_read16(p), group = np_read16(p + IAP2_CONTROL_TLV_TAG_OFFSET);
        if (length < IAP2_CONTROL_TLV_HEADER_BYTES || length > n)
            return 0;
        if (group == IAP2_NP_MEDIA_GROUP || group == IAP2_NP_PLAYBACK_GROUP) {
            if (seen & IAP2_NP_PRESENT(group))
                return 0;
            seen |= IAP2_NP_PRESENT(group);
            if (!np_group(p + IAP2_CONTROL_TLV_HEADER_BYTES, length - IAP2_CONTROL_TLV_HEADER_BYTES,
                          group, &value))
                return 0;
        }
        p += length;
        n -= length;
    }
    *out = value;
    return 1;
}
static void apply_update(struct iap2_now_playing_state *s, const struct iap2_now_playing_state *u) {
    struct iap2_now_playing_state next = *s;
#define TEXT(tag, field)                                                                           \
    if (u->track.present & IAP2_NP_PRESENT(tag))                                                   \
    memcpy(next.track.field, u->track.field, sizeof(next.track.field))
    TEXT(IAP2_NP_TITLE, title);
    TEXT(IAP2_NP_ALBUM, album);
    TEXT(IAP2_NP_ARTIST, artist);
    TEXT(IAP2_NP_GENRE, genre);
    TEXT(IAP2_NP_COMPOSER, composer);
#undef TEXT
    if (u->track.present & IAP2_NP_PRESENT(IAP2_NP_DURATION_MS))
        next.track.duration_ms = u->track.duration_ms;
    next.track.present |= u->track.present;
#define SCALAR(tag, field)                                                                         \
    if (u->playback.present & IAP2_NP_PRESENT(tag))                                                \
    next.playback.field = u->playback.field
    SCALAR(IAP2_NP_STATUS, status);
    SCALAR(IAP2_NP_SHUFFLE, shuffle);
    SCALAR(IAP2_NP_REPEAT, repeat);
#undef SCALAR
    if (u->playback.present & IAP2_NP_PRESENT(IAP2_NP_APP))
        memcpy(next.playback.app, u->playback.app, sizeof(next.playback.app));
    next.playback.present |= u->playback.present;
    if (u->position.present)
        next.position = u->position;
    if (memcmp(&s->track, &next.track, sizeof(s->track))) {
        ++next.revisions[IAP2_NP_TRACK];
        /* The stock Java metadata callback resets position. Republish the last
         * reported elapsed value after metadata, without extrapolating it. */
        ++next.revisions[IAP2_NP_POSITION];
    }
    if (memcmp(&s->playback, &next.playback, sizeof(s->playback)))
        ++next.revisions[IAP2_NP_PLAYBACK];
    if (memcmp(&s->position, &next.position, sizeof(s->position)))
        ++next.revisions[IAP2_NP_POSITION];
    *s = next;
}
int iap2_now_playing_apply_message(struct iap2_now_playing_state *s, const unsigned char *p,
                                   size_t n) {
    struct iap2_now_playing_state update;
    if (!iap2_now_playing_decode(p, n, &update)) {
        return 0;
    }
    apply_update(s, &update);
    return 1;
}
int iap2_now_playing_valid(const struct iap2_now_playing_state *s, unsigned attribute) {
    switch (attribute) {
    case IAP2_NP_TRACK:
        return !!(s->track.present & IAP2_NP_PRESENT(IAP2_NP_TITLE));
    case IAP2_NP_PLAYBACK:
        return !!(s->playback.present & IAP2_NP_PRESENT(IAP2_NP_STATUS));
    case IAP2_NP_POSITION:
        return !!s->position.present;
    default:
        return 0;
    }
}
