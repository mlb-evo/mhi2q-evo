#ifndef MFI_SAP_CHILD_H
#define MFI_SAP_CHILD_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "../../common/mfi/mfi_helper_protocol.h"
/* Local helper lifetime policy, independent of the SI startup deadline. */
enum { MFI_SAP_JOB_TIMEOUT_MS = 38000, MFI_SAP_JOB_READS_PER_TICK = 4 };
struct mfi_sap_job {
    pid_t pid;
    int fd, status, error;
    unsigned started, eof, exited;
    uint64_t start_ms, now_ms;
    size_t used;
    unsigned char bytes[MFI_HELPER_HEADER_SIZE + MFI_SAP_RESPONSE_MAX + 1];
    const char *stage;
};
/* Fresh/reaped jobs only. poll: 0 pending/cancelling, 1 valid result, -1 reaped
 * failure. error may be set while cancellation is awaiting reap. */
int mfi_sap_job_start(struct mfi_sap_job *, const char *,
                      const unsigned char request[MFI_SAP_REQUEST_SIZE], uint64_t now_ms);
int mfi_sap_job_poll(struct mfi_sap_job *, uint64_t now_ms);
void mfi_sap_job_cancel(struct mfi_sap_job *);
void mfi_sap_job_clear(struct mfi_sap_job *);
#endif
