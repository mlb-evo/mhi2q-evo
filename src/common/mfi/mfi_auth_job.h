#ifndef MFI_AUTH_JOB_H
#define MFI_AUTH_JOB_H
#include <sys/types.h>
#include <stdint.h>
#include <stddef.h>
#include "mfi_helper_protocol.h"
struct mfi_auth_job {
    pid_t pid;
    int fd, status, error, eof, exited;
    size_t used;
    uint64_t start, now;
    unsigned char bytes[MFI_HELPER_HEADER_SIZE + MFI_AUTH_CERTIFICATE_MAX + 1];
    const char *stage;
    unsigned child_started;
    int backend_error;
};
/* Fresh/reaped objects only. Completion requires EOF, valid frame and child exit.
 * poll: 0 running (also while cancelling), 1 success, -1 fully reaped failure. */
int mfi_auth_job_start(struct mfi_auth_job *, const char *, unsigned kind,
                       const unsigned char challenge[MFI_AUTH_CHALLENGE_SIZE], uint64_t);
int mfi_auth_job_poll(struct mfi_auth_job *, uint64_t);
void mfi_auth_job_cancel(struct mfi_auth_job *);
void mfi_auth_job_clear(struct mfi_auth_job *);
#endif
