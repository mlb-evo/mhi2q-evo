#ifndef VS_READINESS_H
#define VS_READINESS_H
/* Shared with the existing explicit CarPlay cleanup path. Boot-local only. */
#ifndef VS_STOP_FILE
#define VS_STOP_FILE "/tmp/carplay_supervisor.stop"
#endif
int vs_wait_ready(const char *directory, int main_lane);
#endif
