#ifndef WLAN_INSTANCE_H
#define WLAN_INSTANCE_H
#include <errno.h>
#include <stddef.h>
/* The QNX kernel owns this name for the process lifetime, including SIGKILL.
 * A stale filesystem marker must never determine runtime ownership. */
#ifdef __QNXNTO__
#include <sys/dispatch.h>
#define WR_INSTANCE_OWNER_NAME "wcp-wireless-receiver"
struct wr_instance {
    name_attach_t *owner;
};
static inline void wr_instance_init(struct wr_instance *instance) {
    instance->owner = NULL;
}
static inline int wr_instance_acquire(struct wr_instance *instance, const char *path) {
    (void)path;
    if (instance->owner) {
        errno = EALREADY;
        return 0;
    }
    instance->owner = name_attach(NULL, WR_INSTANCE_OWNER_NAME, 0);
    return instance->owner != NULL;
}
static inline int wr_instance_release(struct wr_instance *instance) {
    if (!instance->owner) {
        return 1;
    }
    if (name_detach(instance->owner, 0) < 0) {
        return 0;
    }
    instance->owner = NULL;
    return 1;
}
#else
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
/* Host fixtures use a kernel record lock. Never unlink its inode: another
 * process may already be waiting on it. Contents are neither read nor written. */
struct wr_instance {
    int fd;
};
static inline void wr_instance_init(struct wr_instance *instance) {
    instance->fd = -1;
}
static inline int wr_instance_metadata(const struct stat *st) {
    return S_ISREG(st->st_mode) && st->st_uid == geteuid() && st->st_nlink == 1 &&
           (st->st_mode & 0777) == 0600;
}
static inline int wr_instance_acquire(struct wr_instance *instance, const char *path) {
    struct stat before, actual;
    struct flock lock;
    int fd, error, exists;
    if (instance->fd >= 0) {
        errno = EALREADY;
        return 0;
    }
    exists = !lstat(path, &before);
    if (!exists && errno != ENOENT) {
        return 0;
    }
    if (exists && !wr_instance_metadata(&before)) {
        errno = EPERM;
        return 0;
    }
    fd = open(path, O_RDWR | O_NONBLOCK | (exists ? 0 : O_CREAT | O_EXCL), 0600);
    if (fd < 0) {
        return 0;
    }
    if (fstat(fd, &actual)) {
        goto failed;
    }
    if (!wr_instance_metadata(&actual) ||
        (exists && (before.st_dev != actual.st_dev || before.st_ino != actual.st_ino))) {
        errno = EPERM;
        goto failed;
    }
    memset(&lock, 0, sizeof(lock));
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETLK, &lock) < 0) {
        goto failed;
    }
    instance->fd = fd;
    return 1;
failed:
    error = errno;
    close(fd);
    errno = error;
    return 0;
}
static inline int wr_instance_release(struct wr_instance *instance) {
    int fd = instance->fd;
    instance->fd = -1;
    return fd < 0 || close(fd) >= 0;
}
#endif
#endif
