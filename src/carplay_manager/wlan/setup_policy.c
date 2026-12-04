#include "setup_policy.h"
static const uint64_t setup_types[] = {RX_STREAM_MAIN_AUDIO,
                                       RX_STREAM_ALT_AUDIO,
                                       RX_STREAM_MAIN_HIGH_AUDIO,
                                       RX_STREAM_MAIN_BUFFERED_AUDIO,
                                       RX_STREAM_SCREEN_MAIN,
                                       RX_STREAM_SCREEN_CLUSTER,
                                       RX_STREAM_DATA};
static const enum ap_setup_role setup_roles[] = {
    AP_SETUP_ROLE_ABSENT, AP_SETUP_ROLE_DEFAULT,   AP_SETUP_ROLE_COMPATIBILITY,
    AP_SETUP_ROLE_MEDIA,  AP_SETUP_ROLE_TELEPHONY, AP_SETUP_ROLE_SPEECH_RECOGNITION,
    AP_SETUP_ROLE_SPEECH, AP_SETUP_ROLE_ALERT};
static const struct ap_setup_policy setup_policy = {
    setup_types, sizeof(setup_types) / sizeof(setup_types[0]), setup_roles,
    sizeof(setup_roles) / sizeof(setup_roles[0])};
const struct ap_setup_policy *wlan_setup_policy(void) {
    return &setup_policy;
}
