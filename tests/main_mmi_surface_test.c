#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_video_decoder/main_surface.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
static int context_handle, window_handle;
static unsigned calls, fail_at, contexts, windows, sleeps, manager_reads, visible_reads,
    adopt_after;
static int visible, managed, shown, retired, disowned, get_error;
static int visible_query_error;
static unsigned visible_query_failures;
static unsigned manager_mismatches, manager_query_failures;
static int manager_query_errno;
static const char *manager_mismatch;
static char logs[32768];
static size_t log_used;
static unsigned id_step, manage_step, hide_step, buffer_step;
static int step(void) {
    if (++calls == fail_at) {
        errno = EIO;
        return -1;
    }
    return 0;
}
int vp_log(const char *format, ...) {
    va_list args;
    va_start(args, format);
    int size = vsnprintf(logs + log_used, sizeof(logs) - log_used, format, args);
    va_end(args);
    assert(size >= 0 && (size_t)size < sizeof(logs) - log_used);
    log_used += (size_t)size;
    return 0;
}
int nanosleep(const struct timespec *request, struct timespec *remaining) {
    (void)remaining;
    assert(request->tv_sec == 0 && request->tv_nsec == 20000000);
    ++sleeps;
    return 0;
}
int screen_create_context(screen_context_t *context, int type) {
    assert(type == 0);
    if (step())
        return -1;
    *context = &context_handle;
    ++contexts;
    return 0;
}
int screen_create_window(screen_window_t *window, screen_context_t context) {
    assert(context == &context_handle);
    if (step())
        return -1;
    *window = &window_handle;
    ++windows;
    return 0;
}
int screen_create_window_group(screen_window_t window, const char *group) {
    assert(window == &window_handle && !strcmp(group, "carplay.main.qnx.screen_render"));
    assert(!visible);
    return step();
}
int screen_set_window_property_iv(screen_window_t window, int property, const int *value) {
    assert(window == &window_handle);
    if (step())
        return -1;
    if (property == SCREEN_PROPERTY_VISIBLE) {
        visible = *value;
        if (*value) {
            assert(managed);
            ++shown;
        } else {
            ++retired;
            if (!hide_step)
                hide_step = calls;
        }
    } else if (property == 14)
        assert(*value == 8);
    else if (property == 48)
        assert(*value == 0x20);
    else if (property == 40 || property == 5)
        assert(value[0] == 1024 && value[1] == 480);
    else
        assert(0);
    return 0;
}
int screen_set_window_property_cv(screen_window_t window, int property, int size,
                                  const char *value) {
    assert(window == &window_handle && !visible);
    if (step())
        return -1;
    if (property == 20) {
        assert(size == 2 && !memcmp(value, "59", 2));
        id_step = calls;
    } else {
        assert(property == 7 && size == 5 && !memcmp(value, "media", 5));
    }
    return 0;
}
int screen_create_window_buffers(screen_window_t window, int count) {
    assert(window == &window_handle && count == 2 && !visible);
    buffer_step = calls + 1;
    return step();
}
int screen_manage_window(screen_window_t window, const char *group) {
    assert(window == &window_handle && !visible && !strcmp(group, "How are you gentlemen?"));
    assert(hide_step < id_step && id_step < buffer_step);
    if (step())
        return -1;
    manage_step = calls;
    managed = 1;
    return 0;
}
int screen_get_window_property_cv(screen_window_t window, int property, int size, char *value) {
    assert(window == &window_handle && property == 152 && size >= 32 && manage_step);
    ++manager_reads;
    if (step() || get_error) {
        errno = EIO;
        return -1;
    }
    if (manager_query_failures) {
        --manager_query_failures;
        errno = manager_query_errno;
        return -1;
    }
    if (manager_mismatches) {
        --manager_mismatches;
        size_t bytes = strlen(manager_mismatch);
        assert(bytes <= (size_t)size);
        /* Saved Screen getter copies only the reply bytes, without padding. */
        memcpy(value, manager_mismatch, bytes);
        return 0;
    }
    strcpy(value, disowned || manager_reads < adopt_after ? "" : "All your base are belong to us!");
    return 0;
}
int screen_get_window_property_iv(screen_window_t window, int property, int *value) {
    assert(window == &window_handle && property == SCREEN_PROPERTY_VISIBLE);
    ++visible_reads;
    if (step() || get_error) {
        errno = EBADF;
        return -1;
    }
    if (visible_query_error || visible_query_failures) {
        if (visible_query_failures) {
            --visible_query_failures;
        }
        errno = EFAULT;
        return -1;
    }
    *value = visible;
    return 0;
}
int screen_flush_context(screen_context_t context, int flags) {
    assert(context == &context_handle && flags == 0);
    return step();
}
int screen_destroy_window(screen_window_t window) {
    assert(window == &window_handle && windows == 1);
    --windows;
    return step();
}
int screen_destroy_context(screen_context_t context) {
    assert(context == &context_handle && contexts == 1 && !windows);
    --contexts;
    return step();
}
static void reset(void) {
    assert(!contexts && !windows);
    calls = fail_at = sleeps = manager_reads = visible_reads = 0;
    adopt_after = 1;
    visible = managed = shown = retired = disowned = get_error = 0;
    visible_query_error = 0;
    visible_query_failures = 0;
    manager_mismatches = manager_query_failures = 0;
    manager_query_errno = EFAULT;
    manager_mismatch = "";
    logs[0] = '\0';
    log_used = 0;
    id_step = manage_step = hide_step = buffer_step = 0;
}
int main(void) {
    unsigned i;
    reset();
    adopt_after = 3;
    VPMainSurface *s = vp_main_surface_create();
    assert(s && sleeps == 2 && !visible && !shown);
    assert(vp_main_surface_window(s) == &window_handle);
    assert(manager_reads == 3 && !visible_reads);
    assert(strstr(logs, "main-surface-ready"));
    assert(!vp_main_surface_present(s) && visible && shown == 1);
    assert(manager_reads == 3 && visible_reads == 1);
    assert(strstr(logs, "main-first-frame"));
    assert(!vp_main_surface_present(s) && shown == 1);
    assert(!vp_main_surface_retire(s) && !visible);
    assert(vp_main_surface_present(s) == -1 && shown == 1);
    assert(!vp_main_surface_destroy(s) && !contexts && !windows);
    /* Every setup call, including adoption query, fails with complete cleanup. */
    for (i = 1; i <= 13; ++i) {
        reset();
        fail_at = i;
        assert(!vp_main_surface_create() && errno == EIO);
        assert(!contexts && !windows && !shown);
    }
    reset();
    adopt_after = 1000;
    assert(!vp_main_surface_create() && errno == ETIMEDOUT);
    assert(sleeps == 100 && !contexts && !windows && !shown);
    /* An adopted, already shown window can have a different manager string,
     * including a persistent mismatch or a getter failure. Runtime health must
     * not query it, retire the decoder, force visibility or re-register it. */
    for (i = 0; i < 3; ++i) {
        reset();
        s = vp_main_surface_create();
        assert(s && !vp_main_surface_present(s) && shown == 1);
        visible = 0;
        disowned = i == 0;
        manager_mismatch = "other-manager";
        manager_mismatches = i == 1 ? 10 : 0;
        manager_query_failures = i == 2 ? 10 : 0;
        manager_query_errno = EBADF;
        unsigned reads_before = manager_reads, manages_before = manage_step;
        for (unsigned frame = 0; frame < 10; ++frame)
            assert(!vp_main_surface_lost(s) && !vp_main_surface_present(s));
        assert(manager_reads == reads_before);
        assert(!visible && shown == 1 && manage_step == manages_before && windows == 1);
        assert(!strstr(logs, "main-surface-lost"));
        assert(!vp_main_surface_destroy(s));
    }
    reset();
    s = vp_main_surface_create();
    assert(s);
    visible_query_failures = 1;
    assert(!vp_main_surface_present(s) && shown == 1);
    assert(strstr(logs, "main-surface-query-retry"));
    assert(manager_reads == 1 && visible_reads == 2);
    disowned = 1;
    visible_query_failures = 1;
    assert(!vp_main_surface_lost(s));
    assert(!vp_main_surface_destroy(s));
    reset();
    s = vp_main_surface_create();
    assert(s && strstr(logs, "main-surface-ready"));
    visible_query_error = 1;
    errno = EIO;
    assert(vp_main_surface_lost(s) && errno == EFAULT);
    assert(manager_reads == 1 && visible_reads == 2);
    assert(strstr(logs, "main-surface-failed operation=get-visible"));
    assert(!shown);
    visible_query_error = 0;
    assert(!vp_main_surface_destroy(s));
    reset();
    s = vp_main_surface_create();
    assert(s);
    get_error = 1;
    assert(vp_main_surface_lost(s) && vp_main_surface_present(s) == -1);
    get_error = 0;
    assert(!vp_main_surface_destroy(s));
    reset();
    s = vp_main_surface_create();
    assert(s);
    fail_at = calls + 2; /* after visibility health query, fail the visibility change */
    assert(vp_main_surface_present(s) == -1 && !shown);
    fail_at = 0;
    assert(!vp_main_surface_destroy(s));
    assert(vp_main_surface_destroy(NULL) == 0);
    puts("Main MMI surface: adoption/first frame/runtime manager independence/failures/cleanup "
         "passed");
    return 0;
}
