/* Execute the real setter, then reproduce QNX's positive-success contract. */
#ifdef fcntl
#undef fcntl
#endif
#include <fcntl.h>
#include <stdarg.h>
unsigned cp_positive_setters;
int cp_positive_fcntl(int fd, int command, ...) {
    if (command == F_GETFL || command == F_GETFD) {
        return fcntl(fd, command);
    }
    va_list args;
    va_start(args, command);
    if (command == F_SETLK || command == F_SETLKW || command == F_GETLK) {
        struct flock *lock = va_arg(args, struct flock *);
        va_end(args);
        int result = fcntl(fd, command, lock);
        if (result >= 0 && (command == F_SETLK || command == F_SETLKW)) {
            ++cp_positive_setters;
            return 5;
        }
        return result;
    }
    int value = va_arg(args, int);
    va_end(args);
    int result = fcntl(fd, command, value);
    if (result >= 0 && (command == F_SETFL || command == F_SETFD)) {
        ++cp_positive_setters;
        return 5;
    }
    return result;
}
