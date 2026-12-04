/* BT adapter: image preparation and legacy diagnostics; shared MFI1 runner. */
#include <sys/stat.h>
#include "bt_auth_helper_image.h"
#ifdef AB_NATIVE_SPAWN
#define MFI_AUTH_JOB_NATIVE_SPAWN AB_NATIVE_SPAWN
#endif
#include "../common/mfi/mfi_auth_job_impl.h"
static char ab_path[96];
static struct mfi_auth_job ab_job = {.fd = -1, .stage = "not_started"};
#define ab_pid ab_job.pid
#define ab_fd ab_job.fd
#define ab_error ab_job.backend_error
#define ab_status ab_job.status
#define ab_used ab_job.used
#define ab_bytes ab_job.bytes
#define ab_child_started ab_job.child_started
#define ab_stage ab_job.stage
#define ab_errno ab_job.error
#define ab_started ab_job.start
#define ab_api mfi_auth_job_impl_api()
static int bt_auth_backend_prepare(void) {
    int fd;
    size_t done = 0;
    snprintf(ab_path, sizeof(ab_path), "/tmp/bt-mfi-auth-%ld", (long)getpid());
    fd = open(ab_path, O_CREAT | O_EXCL | O_WRONLY, 0700);
    if (fd < 0)
        return 0;
    while (done < sizeof(auth_helper_image)) {
        ssize_t n = write(fd, auth_helper_image + done, sizeof(auth_helper_image) - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            close(fd);
            unlink(ab_path);
            return 0;
        }
        done += (size_t)n;
    }
    if (fchmod(fd, 0700)) {
        close(fd);
        unlink(ab_path);
        return 0;
    }
    if (close(fd)) {
        unlink(ab_path);
        return 0;
    }
    return 1;
}
static int bt_auth_backend_start(unsigned kind, const unsigned char challenge[20]) {
    if (ab_pid || ab_fd >= 0)
        return 0; /* Preserve diagnosis of an active job. */
    return mfi_auth_job_impl_start(&ab_job, ab_path, kind, challenge, bt_rfcomm_now_ms());
}
static int bt_auth_backend_poll(void) {
    return mfi_auth_job_impl_poll(&ab_job, bt_rfcomm_now_ms());
}
