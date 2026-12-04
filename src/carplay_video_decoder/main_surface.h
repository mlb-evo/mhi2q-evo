#ifndef VP_MAIN_SURFACE_H
#define VP_MAIN_SURFACE_H
#include <screen/screen.h>
#include "../common/carplay_video_config.h"
/* Saved P5092 stock AirPlay displayable. Context selection stays with SI/HMI. */
#define VP_MAIN_DISPLAYABLE 59
#define VP_MAIN_WINDOW_ID "59"
#define VP_MAIN_WINDOW_CLASS "media"
#define VP_MAIN_WINDOW_GROUP "carplay.main.qnx.screen_render"
#define VP_MAIN_MANAGE_GROUP "How are you gentlemen?"
#define VP_MAIN_MANAGER_STRING "All your base are belong to us!"
#define VP_MAIN_MANAGER_VALUE_BYTES 64u
#define VP_MAIN_INSTANCE_NAME "carplay-main-mmi-id59"
#define VP_MAIN_ADOPTION_TIMEOUT_MS 2000u
#define VP_MAIN_ADOPTION_POLL_MS 20u

typedef struct vp_main_surface VPMainSurface;
/* Hidden managed RGB window. Requires exclusive main-video ownership:
 * do not run concurrently with a stock USB/AirPlay window on displayable59.
 * No context switches, stock-window destruction or automatic recreation. */
VPMainSurface *vp_main_surface_create(void);
screen_window_t vp_main_surface_window(VPMainSurface *);
int vp_main_surface_lost(VPMainSurface *);
/* Called only after the first completed swap. */
int vp_main_surface_present(VPMainSurface *);
int vp_main_surface_retire(VPMainSurface *);
int vp_main_surface_destroy(VPMainSurface *);
#endif
