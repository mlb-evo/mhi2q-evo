#include "media_image.h"
#include "../../third_party/monocypher/monocypher-ed25519.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int fp_media_image_matches(const char *path, const uint8_t expected[64], size_t size) {
    unsigned char bytes[4096], digest[64];
    crypto_sha512_ctx hash;
    struct stat before, after;
    ssize_t n;
    int fd = open(path, O_RDONLY), ok = 0;
    if (fd < 0) {
        return 0;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fstat(fd, &before) < 0 || !S_ISREG(before.st_mode) ||
        before.st_size < 0 || (uint64_t)before.st_size != size) {
        goto done;
    }
    crypto_sha512_init(&hash);
    for (;;) {
        n = read(fd, bytes, sizeof(bytes));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            goto done;
        }
        if (!n) {
            break;
        }
        crypto_sha512_update(&hash, bytes, (size_t)n);
    }
    crypto_sha512_final(&hash, digest);
    ok = fstat(fd, &after) == 0 && before.st_size == after.st_size &&
         before.st_mtime == after.st_mtime && before.st_ctime == after.st_ctime &&
         memcmp(digest, expected, sizeof(digest)) == 0;
done:
    if (close(fd) < 0) {
        ok = 0;
    }
    return ok;
}
