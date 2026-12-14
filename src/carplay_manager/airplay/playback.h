#ifndef AIRPLAY_PLAYBACK_H
#define AIRPLAY_PLAYBACK_H
#include <stdint.h>
/* AirPlay Playback V2 (CarPlay "video in car") wire names. Sources: iOS 27
 * 24A5418b static RE (mhi2-carplay-cluster CARPLAY_VIDEO_PLAYBACK.md) and
 * the independent DiPlay notes. None of it is confirmed by a P5092 capture;
 * only names are defined here, no value semantics beyond those sources. */

/* Session SETUP feature name (features / enabledFeatures). Echo it only
 * when the phone proposed it: an unproposed echo fails activation (-6735). */
#define AP_PLAYBACK_FEATURE "videoPlayback"
/* /info dictionary whose presence CarKit tests, and its permission key. */
#define AP_PLAYBACK_INFO "videoPlaybackInfo"
#define AP_PLAYBACK_INFO_ALLOWED "videoPlaybackAllowed"
#define AP_PLAYBACK_FEATURES_EX "featuresEx"
#define AP_PLAYBACK_CAPABILITIES "playbackCapabilities"
#define AP_PLAYBACK_OFFLINE_HLS "supportsOfflineHLS"
#define AP_PLAYBACK_SHAREPLAY "supportsAirPlayVideoWithSharePlay"
#define AP_PLAYBACK_INTERSTITIALS "supportsInterstitials"
#define AP_PLAYBACK_TIMELINE "supportsIntegratedTimeline"
#define AP_PLAYBACK_METRICS "supportsAVMetrics"
#define AP_PLAYBACK_AUDIO_ONLY_UI "supportsUIForAudioOnlyContent"
#define AP_PLAYBACK_FPS_STOP "supportsFPSSecureStop"
/* DiPlay VideoInCar.featuresEx adds bits 0 and 64 to the transport mask.
 * The meaning of bit 64 and any connection to FCUP remain unconfirmed. */
#define AP_PLAYBACK_FEATURE_BIT_0 UINT64_C(1)
#define AP_PLAYBACK_FEATURE_BIT_64 64u
#define AP_PLAYBACK_SET_ALLOWED "setVideoPlaybackAllowed"

/* POST /command binds to a stream-130 instance with X-Apple-StreamID
 * (AP_HTTP_HEADER_STREAM_ID). Outer /command plist {params: {data: <serialized inner plist>}}. */
#define AP_PLAYBACK_FIELD_PARAMS "params"
#define AP_PLAYBACK_FIELD_DATA "data"
/* Inner player plist. */
#define AP_PLAYBACK_FIELD_TYPE "type"
#define AP_PLAYBACK_FIELD_MESSAGE_ID "messageID"
#define AP_PLAYBACK_FIELD_ITEM "item"
#define AP_PLAYBACK_FIELD_ITEM_UUID "uuid"
#define AP_PLAYBACK_ITEM_URL "Content-Location"
#define AP_PLAYBACK_START_SECONDS "Start-Position-Seconds"
#define AP_PLAYBACK_START_TIME "Start-Position"
#define AP_PLAYBACK_RATE "rate"
#define AP_PLAYBACK_TIME "time"
#define AP_PLAYBACK_TIME_VALUE "value"
#define AP_PLAYBACK_TIME_SCALE "timescale"
#define AP_PLAYBACK_KIND "kind"
#define AP_PLAYBACK_REQUEST "request"
#define AP_PLAYBACK_RESPONSE "response"
#define AP_PLAYBACK_INFO_FIELD "info"
#define AP_PLAYBACK_PROPERTY_FIELD "property"
#define AP_PLAYBACK_PROPERTY_KEY "key"
#define AP_PLAYBACK_PROPERTY_VALUE "value"
#define AP_PLAYBACK_READY "readyToPlay"
#define AP_PLAYBACK_KEEP_UP "playbackLikelyToKeepUp"
#define AP_PLAYBACK_POSITION "position"
#define AP_PLAYBACK_DURATION "duration"
#define AP_PLAYBACK_SEEKABLE "seekableTimeRanges"
#define AP_PLAYBACK_STATE "playbackState"
#define AP_PLAYBACK_EVENT_NAME "name"
#define AP_PLAYBACK_ERROR "error"
#define AP_PLAYBACK_ERROR_DOMAIN "domain"
#define AP_PLAYBACK_ERROR_CODE "code"
#define AP_PLAYBACK_UI_URL_KEY "url"
#define AP_PLAYBACK_UI_URL "videoplayback:"
/* DiPlay generic cannot-play code; no inferred network/DRM diagnosis. */
enum { AP_PLAYBACK_ERROR_INCOMPATIBLE_ASSET = -12927 };
#define AP_PLAYBACK_LOADING "loading"
#define AP_PLAYBACK_PLAYING "playing"
#define AP_PLAYBACK_PAUSED "paused"
#define AP_PLAYBACK_TIME_FLAGS "flags"
#define AP_PLAYBACK_TIME_EPOCH "epoch"
#define AP_PLAYBACK_RANGE_START "start"
enum { AP_PLAYBACK_TIME_VALID = 1, AP_PLAYBACK_TIME_TIMESCALE = 1000 };

/* Inner player message types seen in the receiver dispatcher
 * (_processMessageWithDictionaryInternal) and by DiPlay. */
#define AP_PLAYBACK_INSERT_ITEM "insertPlayQueueItem"
#define AP_PLAYBACK_REMOVE_ITEM "removePlayQueueItem"
#define AP_PLAYBACK_SET_RATE "setRate"
#define AP_PLAYBACK_SEEK "seek"
#define AP_PLAYBACK_STOP "stop"
#define AP_PLAYBACK_INFO_REQUEST "playbackInfo"
#define AP_PLAYBACK_PROPERTY "property"
#define AP_PLAYBACK_SET_PROPERTY "setProperty"
#define AP_PLAYBACK_UNHANDLED_URL "unhandledURL"
#define AP_PLAYBACK_STREAMING_KEY "streamingKey"
#define AP_PLAYBACK_AUTHORIZE_ITEM "authorizeItem"
#define AP_PLAYBACK_REQUEST_UI "requestUI"
#define AP_PLAYBACK_PARAMETERS "setVideoPlaybackParameters"
#define AP_PLAYBACK_AUDIO_ONLY "changeVideoPlaybackToAudioOnly"

/* Internal selectors, not wire values. */
enum ap_playback_message {
    AP_PLAYBACK_MESSAGE_UNKNOWN,
    AP_PLAYBACK_MESSAGE_INSERT_ITEM,
    AP_PLAYBACK_MESSAGE_REMOVE_ITEM,
    AP_PLAYBACK_MESSAGE_SET_RATE,
    AP_PLAYBACK_MESSAGE_SEEK,
    AP_PLAYBACK_MESSAGE_STOP,
    AP_PLAYBACK_MESSAGE_INFO,
    AP_PLAYBACK_MESSAGE_PROPERTY,
    AP_PLAYBACK_MESSAGE_SET_PROPERTY,
    AP_PLAYBACK_MESSAGE_UNHANDLED_URL,
    AP_PLAYBACK_MESSAGE_STREAMING_KEY,
    AP_PLAYBACK_MESSAGE_AUTHORIZE_ITEM,
    AP_PLAYBACK_MESSAGE_REQUEST_UI,
    AP_PLAYBACK_MESSAGE_PARAMETERS,
    AP_PLAYBACK_MESSAGE_AUDIO_ONLY
};
#endif
