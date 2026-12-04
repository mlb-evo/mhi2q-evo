#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../common/mfi/mfi_auth_job_impl.h"
void mfi_auth_job_cancel(struct mfi_auth_job *j) {
    mfi_auth_job_impl_cancel(j);
}
void mfi_auth_job_clear(struct mfi_auth_job *j) {
    mfi_auth_job_impl_clear(j);
}
int mfi_auth_job_start(struct mfi_auth_job *j, const char *path, unsigned kind,
                       const unsigned char challenge[MFI_AUTH_CHALLENGE_SIZE], uint64_t now) {
    return mfi_auth_job_impl_start(j, path, kind, challenge, now);
}
int mfi_auth_job_poll(struct mfi_auth_job *j, uint64_t now) {
    return mfi_auth_job_impl_poll(j, now);
}
