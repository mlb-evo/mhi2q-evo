#ifndef VP_DISPLAY_H
#define VP_DISPLAY_H
#include <stdint.h>
#include "metrics.h"
typedef struct VPDisplay VPDisplay;
VPDisplay *vp_display_open(VPMetrics *, int);
void vp_display_control_fd(VPDisplay *, int);
int vp_display_control(VPDisplay *);
int vp_display_view_mode(VPDisplay *);
int vp_display_refresh(VPDisplay *);
/* Shared tiled output allocation/import. Memory lives until display_close,
 * which must run only after OMX has freed all registered output headers. */
int vp_display_shared(VPDisplay *, unsigned, unsigned, int, unsigned);
void *vp_display_buffer(VPDisplay *, unsigned);
void vp_display_area(VPDisplay *, unsigned);
int vp_display_shared_frame(VPDisplay *, unsigned);
int vp_display_retire(VPDisplay *);
int vp_display_close(VPDisplay *);
#endif
