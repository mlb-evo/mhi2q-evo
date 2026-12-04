/* Model saved P5092 /tmp metadata on real host regular files. */
#define _POSIX_C_SOURCE 200809L
#ifdef lstat
#undef lstat
#endif
#ifdef fstat
#undef fstat
#endif
#include <sys/stat.h>
#include <string.h>
static dev_t mismatch_device;
static ino_t mismatch_inode;
static int mismatch_active;
static int report_qnx_links(int result, struct stat *metadata) {
    if (!result && S_ISREG(metadata->st_mode))
        metadata->st_nlink = 2;
    return result;
}
int cm_test_lstat(const char *path, struct stat *metadata) {
    int result = report_qnx_links(lstat(path, metadata), metadata);
    if (!result && strstr(path, "inode-mismatch.log")) {
        mismatch_device = metadata->st_dev;
        mismatch_inode = metadata->st_ino;
        mismatch_active = 1;
    }
    return result;
}
int cm_test_fstat(int fd, struct stat *metadata) {
    int result = report_qnx_links(fstat(fd, metadata), metadata);
    if (!result && mismatch_active && metadata->st_dev == mismatch_device &&
        metadata->st_ino == mismatch_inode) {
        ++metadata->st_ino;
    }
    return result;
}
