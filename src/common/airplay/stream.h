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
#define AP_STREAM_FIELD_CLIENT_UUID "clientTypeUUID"
#define AP_STREAM_FIELD_DATA_PORT "dataPort"
#define AP_STREAM_FIELD_CONTROL_PORT "controlPort"
/* SETUP reply only: the type130 data stream identifier. */
#define AP_STREAM_FIELD_STREAM_ID "streamID"

/* Captured type130 iAP2 data-stream client identifier. */
#define RX_DATA_CLIENT_TYPE_UUID "E9459FD0-BCAD-4C45-820F-1E72447EF2F2"
/* PlayPort/xcertplay type130 SETUP response stream identifier. */
#define RX_DATA_STREAM_ID 1u

#endif
