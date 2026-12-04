#ifndef CARPLAY_MODES_H
#define CARPLAY_MODES_H
#include "../airplay/plist.h"
/* Local handshake budget after validated native HMI configuration. */
#define CP_SERVICE_START_TIMEOUT_MS 9000u
/* P5092 DSI enums and AirPlay enums have separate namespaces. See the pinned
 * converter tables in p5092-wireless-dsicarplay-provider.md. */
enum { DM_AUDIO = 1, DM_SCREEN = 2, DM_PHONE = 1, DM_NAVIGATION = 2, DM_SPEECH = 3 };
enum { AM_SCREEN = 1, AM_AUDIO = 2, AM_SPEECH = 1, AM_PHONE = 2, AM_NAVIGATION = 3 };
enum { DM_TAKE = 1, DM_UNTAKE = 2, DM_BORROW = 3, DM_UNBORROW = 4 };
enum { AM_NONE = 0, AM_CONTROLLER = 1, AM_ACCESSORY = 2 };
enum { AM_PRIORITY_NORMAL = 100, AM_PRIORITY_HIGH = 500 };
enum { AM_CONSTRAINT_LEVEL_1 = 100, AM_CONSTRAINT_LEVEL_2 = 500, AM_CONSTRAINT_LEVEL_3 = 1000 };
enum {
    AM_SPEECH_NONE = -1,
    AM_SPEECH_OMITTED = 0,
    AM_SPEECH_SPEAKING = 1,
    AM_SPEECH_RECOGNIZING = 2
};
enum {
    DM_VALID = 1,
    DM_INVALID = 2,
    DM_CONFIRM = 0x80,
    DM_ATTRIBUTE_TRACK = 3,
    DM_ATTRIBUTE_PLAYBACK = 4,
    DM_ATTRIBUTE_POSITION = 5,
    DM_ATTRIBUTE_COVERART = 6,
    DM_ATTRIBUTE_TELEPHONY = 7,
    DM_ATTRIBUTE_CALLS = 8,
    DM_ATTRIBUTE_MODES = 9,
    DM_ATTRIBUTE_TEXT_INPUT = 10,
    DM_TEXT_INPUT_INACTIVE = 0,
    DM_TEXT_INPUT_ACTIVE = 1,
    DM_ATTRIBUTE_AUDIO = 12,
    DM_AUDIO_UNKNOWN = 0,
    DM_AUDIO_ALERT = 1,
    DM_AUDIO_MEDIA = 2,
    DM_AUDIO_TELEPHONY = 3,
    DM_AUDIO_SPEECH_RECOGNITION = 4,
    DM_ERROR_INVALID_ARGUMENT = 1,
    DM_ERROR_INVALID_SESSION = 2,
    DM_ERROR_SERVICE_START = 3,
    DM_ERROR_AIRPLAY = 6,
    DM_REQUEST_START = 1000,
    DM_REQUEST_BUTTON = 1002,
    DM_REQUEST_ROTARY = 1004,
    DM_REQUEST_UI = 1006,
    DM_REQUEST_MODE = 1007,
    DM_REQUEST_NIGHT = 1011,
    DM_REQUEST_SIRI = 1012,
    DM_REQUEST_UI_URL = 1015
};
enum {
    DM_COMMAND_MODES,
    DM_COMMAND_UI,
    DM_COMMAND_BUTTON,
    DM_COMMAND_ROTARY,
    DM_COMMAND_SIRI,
    DM_COMMAND_NIGHT,
    DM_COMMAND_UI_URL,
    DM_COMMAND_COUNT
};
enum { DM_SIRI_PREWARM, DM_SIRI_START, DM_SIRI_STOP };
enum { AM_SIRI_PREWARM = 1, AM_SIRI_START = 2, AM_SIRI_STOP = 3 };
#define DM_COMMAND_SET_NIGHT "setNightMode"
#define DM_FIELD_NIGHT "nightMode"
#define DM_COMMAND_REQUEST_SIRI "requestSiri"
#define DM_FIELD_SIRI_ACTION "siriAction"
enum { DM_UI_UNKNOWN, DM_UI_HOME, DM_UI_PHONE, DM_UI_NAVIGATION, DM_UI_MEDIA, DM_UI_NOW_PLAYING };
enum {
    DM_BUTTON_SELECT = 1,
    DM_BUTTON_HOME = 2,
    DM_BUTTON_BACK = 3,
    DM_BUTTON_LEFT = 5,
    DM_BUTTON_RIGHT = 6,
    DM_BUTTON_UP = 7,
    DM_BUTTON_DOWN = 8,
    DM_BUTTON_SKIP_FORWARD = 9,
    DM_BUTTON_SKIP_BACKWARD = 10,
    /* Stock long-press IDs; not represented by our reviewed media descriptor. */
    DM_BUTTON_SEEK_FORWARD = 11,
    DM_BUTTON_SEEK_BACKWARD = 12
};
enum { DM_BUTTON_PRESSED, DM_BUTTON_RELEASED };
enum { DM_RESOLUTION_800, DM_RESOLUTION_960, DM_RESOLUTION_1024, DM_RESOLUTION_CUSTOM };
enum {
    DM_INPUT_KNOB = 1,
    DM_INPUT_LOW_TOUCH = 2,
    DM_INPUT_HIGH_TOUCH = 4,
    DM_INPUT_TOUCHPAD = 8,
    DM_INPUT_MASK = DM_INPUT_KNOB | DM_INPUT_LOW_TOUCH | DM_INPUT_HIGH_TOUCH | DM_INPUT_TOUCHPAD
};
#define DM_PRESET_800_WIDTH 800
#define DM_PRESET_800_HEIGHT 480
#define DM_PRESET_960_WIDTH 960
#define DM_PRESET_960_HEIGHT 540
#define DM_PRESET_1024_WIDTH 1024
#define DM_PRESET_1024_HEIGHT 480
#define DM_MAC_SEPARATOR_STRIDE 3u
#define DM_CONFIG_NAME_BYTES 128u
#define DM_CONFIG_BT_LIMIT 4u
#define DM_CONFIG_BT_BYTES 18u
#define DM_CONFIG_DIMENSION_MAX 4096
#define DM_COMMAND_REQUEST_UI "requestUI"
#define DM_FIELD_URL "url"
enum { DM_PRIORITY_DEFAULT = 0, DM_PRIORITY_HIGH = 1, DM_PRIORITY_LOW = 2 };
enum {
    DM_CONSTRAINT_DEFAULT = 0,
    DM_CONSTRAINT_LEVEL_1 = 1,
    DM_CONSTRAINT_LEVEL_2 = 2,
    DM_CONSTRAINT_LEVEL_3 = 3
};
enum { DM_OWNER_UNKNOWN = 0, DM_OWNER_HU = 1, DM_OWNER_PHONE = 2 };
enum {
    DM_SPEECH_NONE = 0,
    DM_SPEECH_OMITTED = 1,
    DM_SPEECH_SPEAKING = 2,
    DM_SPEECH_RECOGNIZING = 3
};
#define DM_RESOURCE_COUNT 2u
#define DM_APP_COUNT 3u
#define DM_REASON_BYTES 256u
/* Local owned storage limit, including NUL; not an AirPlay protocol limit. */
#define DM_UI_URL_BYTES 1024u
#define DM_QUEUE_CAPACITY 8u
#define DM_EVENT_WRITE_TIMEOUT_MS 3000u
#define DM_COMMAND_CHANGE "changeModes"
#define DM_FIELD_REASON "reasonStr"
#define DM_FIELD_APP_STATES "appStates"
#define DM_FIELD_APP_ID "appStateID"
#define DM_FIELD_SPEECH_MODE "speechMode"
struct dm_resource_request {
    int id, transfer, priority, take, borrow, unborrow;
};
struct dm_app_request {
    int id;
    unsigned char state;
    int speech;
};
struct dm_request {
    uint64_t generation;
    /* Local input diagnostics; never serialized on the wire. */
    uint64_t input_received_ns, input_wake_ns;
    uint64_t input_focus_generation;
    unsigned input_events; /* Original queue requests represented by this report. */
    unsigned input_queue_depth;
    unsigned input_wait_reasons, input_wait_samples;
    unsigned input_wait_mode_cseq, input_wait_iap_cseq, input_wait_video_cseq;
    unsigned kind;
    int argument, button_state;
    unsigned client, resources, apps;
    struct dm_resource_request resource[DM_RESOURCE_COUNT];
    struct dm_app_request app[DM_APP_COUNT];
    char reason[DM_REASON_BYTES];
    unsigned url_present;
    char url[DM_UI_URL_BYTES];
};
struct dm_configuration {
    struct dm_request initial;
    int resolution, width, height, x_offset, y_offset;
    int right_hand_drive, touch_width, touch_height, night;
    int physical_height, physical_width, input_features;
    unsigned bluetooth_count;
    char name[DM_CONFIG_NAME_BYTES];
    char bluetooth[DM_CONFIG_BT_LIMIT][DM_CONFIG_BT_BYTES];
};
int dm_config_validate(const struct dm_configuration *);
int dm_build_params(struct bp_writer *, const struct dm_request *);
int dm_request_type(unsigned kind);
const char *dm_command_name(unsigned kind);
int dm_input_report(const struct dm_request *, unsigned buttons, int x, int y,
                    unsigned char *report);
int dm_encode_input(struct bp_writer *, const unsigned char *report, size_t *);
/* AirPlay current entities; ordering matches its six-word ModeState. */
struct dm_state {
    int screen, audio, phone, speech, speech_mode, navigation;
};
int dm_encode(struct bp_writer *, const struct dm_request *, size_t *);
int dm_parse_text_input(const struct bp_view *, int *state);
int dm_parse(const struct bp_view *, unsigned params, struct dm_state *);
int dm_validate(const struct dm_request *);
int dm_media_button(const struct dm_request *);
/* Eso_Playback array value after a next/previous press or release, given the
 * current value. A release of the other (or no) usage keeps the current one. */
int dm_media_report(const struct dm_request *, unsigned current, unsigned *value);
int dm_encode_playback(struct bp_writer *, unsigned value, size_t *);
int dm_owner(int airplay);
int dm_speech(int airplay);
#endif
