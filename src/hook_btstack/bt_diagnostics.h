#ifndef BT_DIAGNOSTICS_H
#define BT_DIAGNOSTICS_H
#include <stdarg.h>
#include <stdio.h>
#include "../common/async_log.h"
static inline int bt_diag_printf(FILE *ignored, const char *format, ...) {
    va_list args;
    (void)ignored;
    va_start(args, format);
    int result = cp_log_vprintf(format, args);
    va_end(args);
    return result;
}
static inline int bt_diag_puts(const char *text, FILE *ignored) {
    (void)ignored;
    return cp_log_printf("%s", text);
}
static inline int bt_diag_flush(FILE *ignored) {
    (void)ignored;
    return 0;
}
#endif
