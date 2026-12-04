#include "log.h"
#include "../common/async_log.h"
int vp_log_start(int fd) {
    return cp_log_start(fd, "VP");
}
int vp_log(const char *format, ...) {
    va_list args;
    va_start(args, format);
    int result = cp_log_vprintf(format, args);
    va_end(args);
    return result;
}
void vp_log_stop(void) {
    cp_log_stop();
}
unsigned vp_log_dropped(void) {
    return cp_log_dropped();
}
