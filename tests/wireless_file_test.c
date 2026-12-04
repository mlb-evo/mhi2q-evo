#define _DARWIN_C_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
static int sync_calls, fail_sync, fail_write, fail_mode, fail_close;
static int mock_sync(int fd) {
    sync_calls++;
    if (fail_sync) {
        errno = ENOSYS;
        return -1;
    }
    return fsync(fd);
}
static ssize_t mock_write(int fd, const void *p, size_t n) {
    if (fail_write) {
        errno = ENOSPC;
        return -1;
    }
    return write(fd, p, n > 2 ? 2 : n);
}
static int mock_mode(int fd, mode_t mode) {
    if (fail_mode) {
        errno = EPERM;
        return -1;
    }
    return fchmod(fd, mode);
}
static int mock_close(int fd) {
    int rc = close(fd);
    if (fail_close) {
        errno = EIO;
        return -1;
    }
    return rc;
}
#define fsync mock_sync
#define write mock_write
#define fchmod mock_mode
#define close mock_close
#include "../src/common/wireless_file.h"
#undef fsync
#undef write
#undef fchmod
#undef close
int main(void) {
    char dir[] = "/tmp/wcp-file-test.XXXXXX", path[128];
    unsigned char data[] = {1, 2, 3, 4}, readback[4];
    struct wf_error e;
    struct stat st;
    int fd;
    assert(mkdtemp(dir));
    snprintf(path, sizeof(path), "%s/file", dir);
    fail_sync = 1;
    assert(wf_new(path, data, 4, 0700, 0, &e));
    assert(!sync_calls);
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0700);
    fd = open(path, O_RDONLY);
    assert(fd >= 0 && read(fd, readback, 4) == 4 && !memcmp(data, readback, 4));
    close(fd);
    assert(!wf_new(path, data, 4, 0700, 0, &e) && e.number == EEXIST &&
           !strcmp(e.operation, "open"));
    assert(!stat(path, &st));
    unlink(path);
    assert(!wf_new(path, data, 4, 0600, 1, &e) && sync_calls == 1 && e.number == ENOSYS &&
           !strcmp(e.operation, "fsync"));
    assert(access(path, F_OK) < 0);
    fail_write = 1;
    assert(!wf_new(path, data, 4, 0700, 0, &e) && e.number == ENOSPC &&
           !strcmp(e.operation, "write"));
    assert(!e.written && access(path, F_OK) < 0);
    fail_write = 0;
    fail_mode = 1;
    assert(!wf_new(path, data, 4, 0700, 0, &e) && e.number == EPERM &&
           !strcmp(e.operation, "fchmod"));
    assert(e.written == 4 && access(path, F_OK) < 0);
    fail_mode = 0;
    fail_close = 1;
    assert(!wf_new(path, data, 4, 0700, 0, &e) && e.number == EIO && !strcmp(e.operation, "close"));
    assert(access(path, F_OK) < 0);
    fail_close = 0;
    fail_sync = 0;
    assert(wf_new(path, data, 4, 0600, 1, &e) && sync_calls == 2);
    unlink(path);
    rmdir(dir);
    puts("Temporary files without fsync; persistent fsync; exclusive create, short writes and "
         "exact error preservation: PASS");
    return 0;
}
