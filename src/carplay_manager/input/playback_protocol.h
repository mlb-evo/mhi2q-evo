#ifndef CARPLAY_PLAYBACK_PROTOCOL_H
#define CARPLAY_PLAYBACK_PROTOCOL_H
/* Saved Eso_Playback descriptor: one byte selecting a consumer usage from an
 * array. USB and WLAN both send next/previous through this AirPlay HID. */
#define CPB_UUID "80e52f90-d37d-4b89-b6ff-eaf963d83c88"
#define CPB_REPORT_SIZE 1u
enum { CPB_RELEASE = 0, CPB_NEXT = 5, CPB_PREVIOUS = 6 };
#endif
