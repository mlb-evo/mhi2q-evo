#include <assert.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <unistd.h>

static int fail_setter;
static int positive_fcntl(int fd, int command, ...) {
    va_list ap;
    int value, result;
    assert(command == F_SETFD);
    va_start(ap, command);
    value = va_arg(ap, int);
    va_end(ap);
    result = fcntl(fd, command, value);
    if (result < 0 || fail_setter) {
        return -1;
    }
    assert(fcntl(fd, F_GETFD) & FD_CLOEXEC);
    return 7; /* QNX permits positive setter success. */
}
#define fcntl positive_fcntl
#include "../src/hook_media/media_image.c"
#undef fcntl

static void replace(const char *path, const char *bytes, size_t size) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0 && write(fd, bytes, size) == (ssize_t)size && close(fd) == 0);
}
int main(int argc, char **argv) {
    /* FIPS SHA-512 vector for the three bytes "abc". */
    static const uint8_t expected[64] = {
        0xdd, 0xaf, 0x35, 0xa1, 0x93, 0x61, 0x7a, 0xba, 0xcc, 0x41, 0x73, 0x49, 0xae,
        0x20, 0x41, 0x31, 0x12, 0xe6, 0xfa, 0x4e, 0x89, 0xa9, 0x7e, 0xa2, 0x0a, 0x9e,
        0xee, 0xe6, 0x4b, 0x55, 0xd3, 0x9a, 0x21, 0x92, 0x99, 0x2a, 0x27, 0x4f, 0xc1,
        0xa8, 0x36, 0xba, 0x3c, 0x23, 0xa3, 0xfe, 0xeb, 0xbd, 0x45, 0x4d, 0x44, 0x23,
        0x64, 0x3c, 0xe8, 0x0e, 0x2a, 0x9a, 0xc9, 0x4f, 0xa5, 0x4c, 0xa4, 0x9f};
    assert(argc == 2);
    replace(argv[1], "abc", 3);
    assert(fp_media_image_matches(argv[1], expected, 3));
    fail_setter = 1;
    assert(!fp_media_image_matches(argv[1], expected, 3));
    fail_setter = 0;
    assert(!fp_media_image_matches(argv[1], expected, 4));
    replace(argv[1], "abd", 3);
    assert(!fp_media_image_matches(argv[1], expected, 3));
    replace(argv[1], "ab", 2);
    assert(!fp_media_image_matches(argv[1], expected, 3));
    assert(unlink(argv[1]) == 0);
    assert(!fp_media_image_matches(argv[1], expected, 3));
    return 0;
}
