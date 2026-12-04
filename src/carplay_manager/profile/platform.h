#ifndef CARPLAY_PLATFORM_H
#define CARPLAY_PLATFORM_H
/* Local diagnostic results, never DSI wire error codes. The confirmed wire
 * asyncException uses DM_ERROR_AIRPLAY and the originating DSI request type. */
enum wd_error {
    WD_OK,
    WD_ERR_PROVIDER_UNAVAILABLE,
    WD_ERR_INVALID_ARGUMENTS,
    WD_ERR_RESOURCE_ARRAY,
    WD_ERR_APP_ARRAY,
    WD_ERR_REASON_STRING,
    WD_ERR_CLIENT_UNKNOWN,
    WD_ERR_ACK_UNAVAILABLE,
    WD_ERR_STOPPING,
    WD_ERR_NATIVE_FAILED,
    WD_ERR_OBSERVE,
    WD_ERR_SESSION_NOT_READY,
    WD_ERR_QUEUE_FULL,
    WD_ERR_SESSION_CLOSED,
    WD_ERR_ENCODE,
    WD_ERR_CSEQ,
    WD_ERR_HEADER,
    WD_ERR_EVENT_QUEUE,
    WD_ERR_RESPONSE_TIMEOUT,
    WD_ERR_PHONE_RESPONSE,
    WD_ERR_STALE_GENERATION,
    WD_ERR_CONFIGURATION,
    WD_ERR_INPUT_FOCUS,
    WD_ERR_START_TIMEOUT,
    WD_ERROR_COUNT
};
/* Head-input observations are sampled at resource dispatch, not exact wait durations. */
enum wd_input_wait_reason {
    WD_INPUT_WAIT_NOT_READY = 1u << 0,
    WD_INPUT_WAIT_MODE = 1u << 1,
    WD_INPUT_WAIT_IAP = 1u << 2,
    WD_INPUT_WAIT_VIDEO = 1u << 3,
    WD_INPUT_WAIT_SPACE = 1u << 4
};
#endif
