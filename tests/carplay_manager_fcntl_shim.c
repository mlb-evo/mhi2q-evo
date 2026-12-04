/* Preserve real host fd behavior but model QNX's positive setter success. */
#define _POSIX_C_SOURCE 200809L
#ifdef fcntl
#undef fcntl
#endif
#include <fcntl.h>
#include <stdarg.h>
int cm_test_fcntl(int fd, int command, ...) {
    if (command == F_GETFL || command == F_GETFD)
        return fcntl(fd, command);
    va_list arguments;
    va_start(arguments, command);
    int value = va_arg(arguments, int);
    va_end(arguments);
    int result = fcntl(fd, command, value);
    if (result >= 0 && (command == F_SETFL || command == F_SETFD))
        return 1;
    return result;
}
