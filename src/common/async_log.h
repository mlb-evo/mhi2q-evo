#ifndef CP_ASYNC_LOG_H
#define CP_ASYNC_LOG_H
#include <stdarg.h>
/* One bounded queue per process; start before workers, stop after workers.
 * Producers never write to the sink. Full/oversized records are dropped.
 * The queue mutex protects bounded memory copies only; no IO under that lock.
 * Tag is a static string used only for queue diagnostics. Shutdown waits <=300ms.
 * Do not call from signal handlers; no synchronous fallback. A drained/stopped
 * queue can restart; a detached blocked writer retains its storage until exit. */
int cp_log_start(int fd, const char *tag);
int cp_log_printf(const char *format, ...) __attribute__((format(printf, 1, 2)));
int cp_log_vprintf(const char *format, va_list args);
int cp_log_puts(const char *line);
int cp_log_module(const char *module, const char *format, ...)
    __attribute__((format(printf, 2, 3)));
void cp_log_stop(void);
unsigned cp_log_dropped(void);
#endif
