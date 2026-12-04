#ifndef VS_SESSION_CONTROL_H
#define VS_SESSION_CONTROL_H
#include "../common/carplay_video/intent.h"
#include "../common/carplay_video/receiver_ipc.h"
#ifndef VS_SESSION_CONTROL_PORT
#define VS_SESSION_CONTROL_PORT CV_MAP_PORT
#endif
typedef struct {
    int listener, client, connected, view, menu, video_active, splash_active, main_active;
    /* Last reported VC map selection; survives Java IPC reconnects. */
    int cluster_map;
    uint64_t video_epoch;
    int (*zoom)(void *, uint64_t, int);
    void *zoom_context;
    double seen;
    char data[128];
    unsigned used;
    VPIntent intent;
} VSSessionControl;
int vs_session_control_open(VSSessionControl *);
int vs_session_control_poll(VSSessionControl *, double);
void vs_session_control_close(VSSessionControl *);
#endif
