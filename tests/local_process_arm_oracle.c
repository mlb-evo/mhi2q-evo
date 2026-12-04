#include "../src/common/local_process.h"
#include <errno.h>
#include <string.h>
#include <sys/procfs.h>
static unsigned fixture_mode, info_calls;
unsigned cp_process_fixture_reset(unsigned mode) {
    fixture_mode = mode;
    info_calls = 0;
    return sizeof(struct cp_process_identity);
}
/* Only INFO is allowed: executable/debug/auxv/mapping queries fail this oracle. */
int cp_process_fixture_devctl(int fd, int command, void *data, size_t size, int *info) {
    (void)info;
    if (fd != 42 || fixture_mode == 4)
        return EIO;
    if (command != DCMD_PROC_INFO || size != sizeof(procfs_info))
        return EINVAL;
    procfs_info *p = data;
    memset(p, 0, size);
    p->pid = fixture_mode == 3 ? 9999 : 4242;
    p->euid = fixture_mode == 2 && info_calls ? 1 : 0;
    p->egid = fixture_mode == 5 && info_calls ? 18 : 17;
    p->start_time = fixture_mode == 6 ? 0 : fixture_mode == 1 && info_calls ? 78 : 77;
    ++info_calls;
    return EOK;
}
int cp_process_fixture_check(const struct cp_process_identity *p) {
    return p->peer.pid == 4242 && p->peer.uid == 0 && p->peer.gid == 17 && p->birth == 77;
}
