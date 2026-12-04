#define _POSIX_C_SOURCE 200809L
#ifdef fcntl
#undef fcntl
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
static unsigned setter_count, fail_at;
static int failed_fd;
void wd_test_fcntl_failure(unsigned index) {
    setter_count = 0;
    fail_at = index;
    failed_fd = -1;
}
int wd_test_fcntl_failed_fd(void) {
    return failed_fd;
}
int wd_test_fcntl(int fd, int command, ...) {
    if (command == F_GETFL || command == F_GETFD)
        return fcntl(fd, command);
    va_list arguments;
    va_start(arguments, command);
    int value = va_arg(arguments, int);
    va_end(arguments);
    if ((command == F_SETFL || command == F_SETFD) && ++setter_count == fail_at) {
        failed_fd = fd;
        errno = EIO;
        return -1;
    }
    int result = fcntl(fd, command, value);
    /* Perform the real operation before reporting positive QNX setter success. */
    if (result >= 0 && (command == F_SETFL || command == F_SETFD))
        return 1;
    return result;
}
