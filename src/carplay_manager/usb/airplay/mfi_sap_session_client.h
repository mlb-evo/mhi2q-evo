#ifndef MFI_SAP_SESSION_CLIENT_H
#define MFI_SAP_SESSION_CLIENT_H
#include "../../../common/mfi/mfi_sap_session_protocol.h"
#include <sys/types.h>
/* Internal process policy in milliseconds; unrelated to AirPlay wire values. */
enum { MSS_REQUEST_TIMEOUT_MS = 38000, MSS_STOP_GRACE_MS = 500, MSS_IO_PER_TICK = 4 };
struct mss_client {
    pid_t pid;
    int fd, error, child_status;
    const char *stage;
    uint64_t epoch, now_ms, request_ms, stop_ms;
    uint32_t next_request;
    struct mss_header expected;
    unsigned authenticated, busy, result, closing, stopping;
    unsigned tx_size, tx_offset, rx_size, reply_size;
    unsigned char tx[MSS_HEADER_BYTES + MSS_REQUEST_MAX];
    unsigned char rx[MSS_HEADER_BYTES + MSS_PAYLOAD_MAX + 1];
};
/* Initialize only a new/unowned object. Clear requires a reaped child. */
void mss_client_init(struct mss_client *);
int mss_client_clear(struct mss_client *);
int mss_client_start(struct mss_client *, const char *path, uint64_t epoch, uint64_t now_ms);
int mss_client_request(struct mss_client *, uint64_t epoch, enum mss_operation,
                       const unsigned char *, unsigned size, uint64_t now_ms);
/* poll: 0 pending/idle/reaping, 1 result, -1 fully reaped failure. */
int mss_client_poll(struct mss_client *, uint64_t epoch, uint64_t now_ms);
void mss_client_cancel(struct mss_client *, uint64_t now_ms);
void mss_client_discard_result(struct mss_client *);
int mss_client_result(const struct mss_client *, const unsigned char **, unsigned *);
#endif
