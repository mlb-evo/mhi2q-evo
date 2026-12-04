#include "screen_commands.h"
#include "commands.h"
#include "../../common/carplay_video/receiver_ipc.h"
#include <string.h>
int carplay_screen_command(struct bp_writer *w, const char *uuid, unsigned event, size_t *size) {
    if (!w || !uuid || strlen(uuid) != CP_SCREEN_UUID_BYTES - 1 || !size ||
        (event != CV_EVENT_IDR && event != CV_EVENT_FULL && event != CV_EVENT_SMALL &&
         event != CV_EVENT_CLASSIC && event != CV_EVENT_ZOOM_IN && event != CV_EVENT_ZOOM_OUT)) {
        return 0;
    }
    unsigned keys[4], values[4], count = 1;
    bp_init(w);
    keys[0] = (unsigned)bp_text(w, AP_STREAM_FIELD_UUID);
    values[0] = (unsigned)bp_text(w, uuid);
    int zoom = event == CV_EVENT_ZOOM_IN || event == CV_EVENT_ZOOM_OUT;
    if (zoom) {
        keys[count] = (unsigned)bp_text(w, WM_FIELD_ZOOM_DIRECTION);
        values[count++] = (unsigned)bp_int(w, event == CV_EVENT_ZOOM_IN ? CP_ZOOM_IN : CP_ZOOM_OUT);
    } else if (event != CV_EVENT_IDR) {
        unsigned view = event == CV_EVENT_CLASSIC ? CV_VIEW_CLASSIC
                        : event == CV_EVENT_SMALL ? CV_VIEW_SMALL
                                                  : CV_VIEW_FULL;
        keys[count] = (unsigned)bp_text(w, WM_FIELD_VIEW_INDEX);
        values[count++] = (unsigned)bp_int(w, view);
        keys[count] = (unsigned)bp_text(w, WM_FIELD_ANIMATION_MS);
        values[count++] = (unsigned)bp_int(w, 0);
        keys[count] = (unsigned)bp_text(w, WM_FIELD_ADJACENT_VIEWS);
        values[count++] = (unsigned)bp_array(w, NULL, 0);
    }
    unsigned params = (unsigned)bp_object(w, keys, values, count);
    keys[0] = (unsigned)bp_text(w, WC_TYPE);
    values[0] = (unsigned)bp_text(w, zoom                    ? WM_COMMAND_ZOOM
                                     : event == CV_EVENT_IDR ? WM_COMMAND_IDR
                                                             : WM_COMMAND_VIEW);
    keys[1] = (unsigned)bp_text(w, WC_PARAMS);
    values[1] = params;
    int root = bp_object(w, keys, values, 2);
    return root >= 0 && bp_finish(w, (unsigned)root, size);
}
