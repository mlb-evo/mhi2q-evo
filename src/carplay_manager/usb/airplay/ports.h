#ifndef CARPLAY_DEPLOYMENT_PORTS_H
#define CARPLAY_DEPLOYMENT_PORTS_H
/* Sole USB deployment endpoint policy; these are not Apple protocol constants.
 * SETUP returns successfully bound ports, and the reviewed PF profiles agree. */
#define CP_WIRED_EVENT_PORT 5001u
#define CP_WIRED_TIMING_PORT 6020u
#define CP_WIRED_AUDIO_MAIN_DATA_PORT 42106u
#define CP_WIRED_AUDIO_MAIN_CONTROL_PORT 42107u
#define CP_WIRED_AUDIO_ALT_DATA_PORT 42108u
#define CP_WIRED_AUDIO_ALT_CONTROL_PORT 42109u
/* Type-103 buffered media TCP listener on the USB IPv6 link. */
#define CP_WIRED_AUDIO_BUFFERED_DATA_PORT 42112u
#define CP_WIRED_SETTINGS_PORT 42113u
#endif
