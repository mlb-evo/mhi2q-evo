/* Explicit decode-only backend. No Screen/EGL/GLES imports or display objects. */
#include "display.h"
#include <stddef.h>
#ifndef CARPLAY_CLUSTER_DIAGNOSTIC
#error Headless backend requires an explicit wireless diagnostic profile
#endif
VPDisplay *vp_display_open(VPMetrics *m, int overlay) {
    (void)m;
    (void)overlay;
    return NULL;
}
void vp_display_control_fd(VPDisplay *v, int fd) {
    (void)v;
    (void)fd;
}
int vp_display_control(VPDisplay *v) {
    (void)v;
    return -1;
}
int vp_display_view_mode(VPDisplay *v) {
    (void)v;
    return -1;
}
int vp_display_refresh(VPDisplay *v) {
    (void)v;
    return -1;
}
int vp_display_shared(VPDisplay *v, unsigned n, unsigned size, int stride, unsigned height) {
    (void)v;
    (void)n;
    (void)size;
    (void)stride;
    (void)height;
    return -1;
}
void *vp_display_buffer(VPDisplay *v, unsigned slot) {
    (void)v;
    (void)slot;
    return NULL;
}
void vp_display_area(VPDisplay *v, unsigned area) {
    (void)v;
    (void)area;
}
int vp_display_shared_frame(VPDisplay *v, unsigned slot) {
    (void)v;
    (void)slot;
    return -1;
}
/* Decode-only cleanup legitimately passes NULL; unexpected objects fail. */
int vp_display_retire(VPDisplay *v) {
    return v ? -1 : 0;
}
int vp_display_close(VPDisplay *v) {
    return v ? -1 : 0;
}
