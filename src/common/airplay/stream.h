#ifndef AIRPLAY_STREAM_H
#define AIRPLAY_STREAM_H

/* AirPlay stream type is not an audio role or direction.
 * The native /info profile also uses the screen IDs for its display types. */
enum receiver_stream_type {
    RX_STREAM_MAIN_AUDIO = 100,
    RX_STREAM_ALT_AUDIO = 101,
    /* Main high audio (AAC over UDP), advertised without decoder support. */
    RX_STREAM_MAIN_HIGH_AUDIO = 102,
    /* Buffered media over TCP/APAP, AAC-LC stereo. */
    RX_STREAM_MAIN_BUFFERED_AUDIO = 103,
    RX_STREAM_SCREEN_MAIN = 110,
    RX_STREAM_SCREEN_CLUSTER = 111,
    RX_STREAM_DATA = 130
};

#define AP_STREAM_FIELD_LIST "streams"
#define AP_STREAM_FIELD_TYPE "type"
#define AP_STREAM_FIELD_ID "streamConnectionID"
#define AP_STREAM_FIELD_UUID "uuid"
#define AP_STREAM_FIELD_SEED "seed"
/* Wire key clientTypeUUID: the stream-130 client class (internal name kept). */
#define AP_STREAM_FIELD_CLIENT_UUID "clientTypeUUID"
/* Wire key clientUUID: the stream-130 client instance, distinct from both
 * clientTypeUUID and the display uuid. */
#define AP_STREAM_FIELD_CLIENT_INSTANCE_UUID "clientUUID"
/* Remote-control SETUP keys (iOS 27 static RE, mhi2-carplay-cluster
 * CARPLAY_VIDEO_PLAYBACK.md); values are not confirmed by a capture. */
#define AP_STREAM_FIELD_SESSION_TYPE "sessionType"
#define AP_STREAM_FIELD_CONTROL_TYPE "controlType"
#define AP_STREAM_FIELD_CHANNEL_ID "channelID"
#define AP_STREAM_FIELD_WANTS_DEDICATED_SOCKET "wantsDedicatedSocket"
#define AP_STREAM_FIELD_SEND_MESSAGE_AS_IS "sendMessageAsIs"
#define AP_STREAM_FIELD_DATA_PORT "dataPort"
#define AP_STREAM_FIELD_CONTROL_PORT "controlPort"
/* SETUP reply only: the type130 data stream identifier. */
#define AP_STREAM_FIELD_STREAM_ID "streamID"

/* Captured type130 iAP2 data-stream client identifier. */
#define RX_DATA_CLIENT_TYPE_UUID "E9459FD0-BCAD-4C45-820F-1E72447EF2F2"
/* PlayPort/xcertplay type130 SETUP response stream identifier. */
#define RX_DATA_STREAM_ID 1u
#define RX_SETTINGS_CLIENT_TYPE_UUID "BB493F61-A6B8-4769-8D74-80C23A9F71C4"
#define RX_SETTINGS_STREAM_ID 2u
/* Type130 remote-control client classes (iOS 27 static RE; DiPlay reports
 * the same values against the Xcode 27 CarPlay Simulator). Playback V2 has
 * no data socket; overlay UI is classified but not implemented. */
#define RX_PLAYBACK_CLIENT_TYPE_UUID "A6B27562-B43A-4F2D-B75F-82391E250194"
#define RX_OVERLAY_CLIENT_TYPE_UUID "E3DC3EA6-E6C3-4B30-847C-B7ACFEBEA654"
/* Canonical textual UUID: 8-4-4-4-12 hexadecimal digits. */
#define RX_UUID_TEXT_BYTES 36u

#endif
