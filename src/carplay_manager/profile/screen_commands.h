#ifndef CARPLAY_SCREEN_COMMANDS_H
#define CARPLAY_SCREEN_COMMANDS_H
#include "../airplay/plist.h"
#include "../../common/airplay/stream.h"
/* AirPlay display metadata and event command fields, shared by transports. */
#define WM_FIELD_DISPLAYS "displays"
#define WM_FIELD_VIEW_INDEX "viewAreaIndex"
#define WM_FIELD_ANIMATION_MS "animationDurationMillis"
#define WM_FIELD_ADJACENT_VIEWS "adjacentViewAreas"
#define CP_SCREEN_FEATURE_ALT "altScreen"
#define CP_SCREEN_FEATURE_VIEWS "viewAreas"
#define CP_SCREEN_FIELD_FEATURES "features"
#define WM_COMMAND_IDR "forceKeyFrame"
#define WM_COMMAND_VIEW "updateViewArea"
#define WM_COMMAND_ZOOM "changeMapZoomLevel"
#define WM_FIELD_ZOOM_DIRECTION "zoomDirection"
enum { CP_ZOOM_IN = 0, CP_ZOOM_OUT = 1 };
enum { CP_SCREEN_UUID_BYTES = 37 };
/* event is CV_EVENT_IDR/FULL/SMALL/CLASSIC from the common video service IPC. */
int carplay_screen_command(struct bp_writer *, const char *uuid, unsigned event, size_t *size);
#endif
