#define _POSIX_C_SOURCE 200809L
#include "main_surface.h"
#include "log.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef SCREEN_PROPERTY_MANAGER_STRING
#define SCREEN_PROPERTY_MANAGER_STRING 152
#endif
struct vp_main_surface {
    screen_context_t context;
    screen_window_t window;
    int visible, retired;
};
static int failure(const char *operation) {
    int saved = errno;
    vp_log("VP main-surface-failed operation=%s errno=%d\n", operation, saved);
    errno = saved;
    return -1;
}
static int adopted(VPMainSurface *s, char manager[VP_MAIN_MANAGER_VALUE_BYTES]) {
    memset(manager, 0, VP_MAIN_MANAGER_VALUE_BYTES);
    errno = 0;
    if (screen_get_window_property_cv(s->window, SCREEN_PROPERTY_MANAGER_STRING,
                                      VP_MAIN_MANAGER_VALUE_BYTES - 1, manager))
        return failure("get-manager");
    return !strcmp(manager, VP_MAIN_MANAGER_STRING);
}
VPMainSurface *vp_main_surface_create(void) {
    VPMainSurface *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    int hidden = 0, format = SCREEN_FORMAT_RGBA8888, usage = SCREEN_USAGE_OPENGL_ES2;
    int size[2] = {CP_MAIN_VIDEO_W, CP_MAIN_VIDEO_H};
#define MAIN_REQUIRED(call, operation)                                                             \
    do {                                                                                           \
        errno = 0;                                                                                 \
        if ((call)) {                                                                              \
            failure(operation);                                                                    \
            goto fail;                                                                             \
        }                                                                                          \
    } while (0)
    MAIN_REQUIRED(screen_create_context(&s->context, SCREEN_APPLICATION_CONTEXT), "create-context");
    MAIN_REQUIRED(screen_create_window(&s->window, s->context), "create-window");
    /* Hide before assigning an ID or publishing the window to DisplayManager. */
    MAIN_REQUIRED(screen_set_window_property_iv(s->window, SCREEN_PROPERTY_VISIBLE, &hidden),
                  "hide");
    MAIN_REQUIRED(screen_create_window_group(s->window, VP_MAIN_WINDOW_GROUP), "create-group");
    MAIN_REQUIRED(screen_set_window_property_cv(s->window, SCREEN_PROPERTY_CLASS,
                                                sizeof(VP_MAIN_WINDOW_CLASS) - 1,
                                                VP_MAIN_WINDOW_CLASS),
                  "set-class");
    MAIN_REQUIRED(screen_set_window_property_cv(s->window, SCREEN_PROPERTY_ID_STRING,
                                                sizeof(VP_MAIN_WINDOW_ID) - 1, VP_MAIN_WINDOW_ID),
                  "set-id");
    MAIN_REQUIRED(screen_set_window_property_iv(s->window, SCREEN_PROPERTY_FORMAT, &format),
                  "set-format");
    MAIN_REQUIRED(screen_set_window_property_iv(s->window, SCREEN_PROPERTY_USAGE, &usage),
                  "set-usage");
    MAIN_REQUIRED(screen_set_window_property_iv(s->window, SCREEN_PROPERTY_SIZE, size), "set-size");
    MAIN_REQUIRED(screen_set_window_property_iv(s->window, SCREEN_PROPERTY_BUFFER_SIZE, size),
                  "set-buffer-size");
    MAIN_REQUIRED(screen_create_window_buffers(s->window, 2), "create-buffers");
    MAIN_REQUIRED(screen_manage_window(s->window, VP_MAIN_MANAGE_GROUP), "manage-window");
    /* Positive adoption, not just a valid native handle, before OMX starts. */
    unsigned waited;
    for (waited = 0; waited <= VP_MAIN_ADOPTION_TIMEOUT_MS; waited += VP_MAIN_ADOPTION_POLL_MS) {
        char manager[VP_MAIN_MANAGER_VALUE_BYTES];
        int ready = adopted(s, manager);
        if (ready < 0)
            goto fail;
        if (ready) {
            vp_log("VP main-surface-ready id=%d size=%dx%d hidden=1 managed=1\n",
                   VP_MAIN_DISPLAYABLE, size[0], size[1]);
            return s;
        }
        if (waited == VP_MAIN_ADOPTION_TIMEOUT_MS)
            break;
        struct timespec pause = {0, VP_MAIN_ADOPTION_POLL_MS * 1000000u};
        if (nanosleep(&pause, NULL)) {
            failure("adoption-wait");
            goto fail;
        }
    }
    errno = ETIMEDOUT;
    failure("adoption-timeout");
fail:;
    int saved = errno;
    vp_main_surface_destroy(s);
    errno = saved;
    return NULL;
#undef MAIN_REQUIRED
}
screen_window_t vp_main_surface_window(VPMainSurface *s) {
    return s ? s->window : NULL;
}
int vp_main_surface_lost(VPMainSurface *s) {
    if (!s || !s->window || s->retired)
        return 1;
    int visible = -1;
    errno = 0;
    int rc = screen_get_window_property_iv(s->window, SCREEN_PROPERTY_VISIBLE, &visible);
    /* P5092 captures show EFAULT followed by a successful query on the same
     * adopted window. Retry once; persistent failures still retire the route. */
    if (rc && errno == EFAULT) {
        vp_log("VP main-surface-query-retry property=%d errno=%d\n", SCREEN_PROPERTY_VISIBLE,
               errno);
        errno = 0;
        rc = screen_get_window_property_iv(s->window, SCREEN_PROPERTY_VISIBLE, &visible);
    }
    if (rc) {
        failure("get-visible");
        return 1;
    }
    /* The manager string acknowledges initial adoption; subsequent values do
     * not establish whether this window can present frames. */
    return 0;
}
int vp_main_surface_present(VPMainSurface *s) {
    if (vp_main_surface_lost(s))
        return -1;
    if (s->visible)
        return 0;
    int visible = 1;
    if (screen_set_window_property_iv(s->window, SCREEN_PROPERTY_VISIBLE, &visible))
        return failure("show-first-frame");
    if (screen_flush_context(s->context, 0))
        return failure("flush-first-frame");
    s->visible = 1;
    vp_log("VP main-first-frame id=%d visible=1\n", VP_MAIN_DISPLAYABLE);
    return 0;
}
int vp_main_surface_retire(VPMainSurface *s) {
    if (!s || s->retired)
        return 0;
    s->retired = 1;
    if (!s->window)
        return 0;
    int hidden = 0, result = 0;
    if (screen_set_window_property_iv(s->window, SCREEN_PROPERTY_VISIBLE, &hidden))
        result = failure("retire-hide");
    if (screen_flush_context(s->context, 0))
        result = failure("retire-flush");
    s->visible = 0;
    return result;
}
int vp_main_surface_destroy(VPMainSurface *s) {
    if (!s)
        return 0;
    int result = vp_main_surface_retire(s);
    if (s->window && screen_destroy_window(s->window))
        result = failure("destroy-window");
    if (s->context && screen_destroy_context(s->context))
        result = failure("destroy-context");
    free(s);
    return result;
}
