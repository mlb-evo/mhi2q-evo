#ifndef WIRELESS_FILE_H
#define WIRELESS_FILE_H
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
struct wf_error {
    const char *path, *operation;
    int number;
    size_t written;
};
/* Boot-local /tmp files need visibility, not persistence across reboot.
 * Keep fsync mandatory for persistent identity; never ignore its errors there. */
static int wf_new(const char *path, const unsigned char *data, size_t n, unsigned mode, int durable,
                  struct wf_error *e) {
    int fd, saved;
    size_t at = 0;
    e->path = path;
    e->operation = "open";
    e->number = 0;
    e->written = 0;
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, (mode_t)mode);
    if (fd < 0) {
        e->number = errno;
        return 0;
    }
    e->operation = "write";
    while (at < n) {
        ssize_t k = write(fd, data + at, n - at);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) {
            if (!k)
                errno = EIO;
            goto fail;
        }
        at += (size_t)k;
        e->written = at;
    }
    e->operation = "fchmod";
    if (fchmod(fd, (mode_t)mode))
        goto fail;
    if (durable) {
        e->operation = "fsync";
        if (fsync(fd))
            goto fail;
    }
    e->operation = "close";
    if (close(fd)) {
        saved = errno;
        unlink(path);
        e->number = saved;
        errno = saved;
        return 0;
    }
    e->operation = "complete";
    return 1;
fail:
    saved = errno;
    close(fd);
    unlink(path);
    e->number = saved;
    errno = saved;
    return 0;
}
#endif
