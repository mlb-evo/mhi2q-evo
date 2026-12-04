/* Host-only subset matching the repository's build-time Screen header.
 * Matching constants does not establish getter support on the P5092 runtime. */
#ifndef MAIN_MMI_TEST_SCREEN_H
#define MAIN_MMI_TEST_SCREEN_H
#include <stddef.h>
typedef void *screen_context_t;
typedef void *screen_window_t;
#define SCREEN_APPLICATION_CONTEXT 0
#define SCREEN_FORMAT_RGBA8888 8
#define SCREEN_USAGE_OPENGL_ES2 0x20
#define SCREEN_PROPERTY_VISIBLE 51
#define SCREEN_PROPERTY_BUFFER_SIZE 5
#define SCREEN_PROPERTY_CLASS 7
#define SCREEN_PROPERTY_FORMAT 14
#define SCREEN_PROPERTY_ID_STRING 20
#define SCREEN_PROPERTY_SIZE 40
#define SCREEN_PROPERTY_USAGE 48
#define SCREEN_PROPERTY_POSITION 35
#define SCREEN_PROPERTY_SOURCE_SIZE 42
#define SCREEN_PROPERTY_ZORDER 54
int screen_create_context(screen_context_t *, int);
int screen_create_window(screen_window_t *, screen_context_t);
int screen_create_window_group(screen_window_t, const char *);
int screen_set_window_property_iv(screen_window_t, int, const int *);
int screen_set_window_property_cv(screen_window_t, int, int, const char *);
int screen_get_window_property_iv(screen_window_t, int, int *);
int screen_get_window_property_cv(screen_window_t, int, int, char *);
int screen_create_window_buffers(screen_window_t, int);
int screen_manage_window(screen_window_t, const char *);
int screen_flush_context(screen_context_t, int);
int screen_destroy_window(screen_window_t);
int screen_destroy_context(screen_context_t);
#endif
