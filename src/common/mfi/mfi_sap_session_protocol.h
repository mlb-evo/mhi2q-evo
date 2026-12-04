#ifndef MFI_SAP_SESSION_PROTOCOL_H
#define MFI_SAP_SESSION_PROTOCOL_H
#define MSS_WORKER_ARGUMENT "--session-worker"
#include <stddef.h>
#include <stdint.h>
#include "mfi_helper_protocol.h"
/* Private duplex IPC, separate from the existing one-shot SAP1 response. */
#define MSS_MAGIC "MSS1"
enum {
    MSS_MAGIC_BYTES = 4,
    MSS_VERSION = 1,
    MSS_BYTE_BITS = 8,
    MSS_VERSION_BYTES = 1,
    MSS_OPERATION_BYTES = 1,
    MSS_STATUS_BYTES = 2,
    MSS_REQUEST_BYTES = 4,
    MSS_EPOCH_BYTES = 8,
    MSS_LENGTH_BYTES = 4,
    MSS_VERSION_OFFSET = MSS_MAGIC_BYTES,
    MSS_OPERATION_OFFSET = MSS_VERSION_OFFSET + MSS_VERSION_BYTES,
    MSS_STATUS_OFFSET = MSS_OPERATION_OFFSET + MSS_OPERATION_BYTES,
    MSS_REQUEST_OFFSET = MSS_STATUS_OFFSET + MSS_STATUS_BYTES,
    MSS_EPOCH_OFFSET = MSS_REQUEST_OFFSET + MSS_REQUEST_BYTES,
    MSS_LENGTH_OFFSET = MSS_EPOCH_OFFSET + MSS_EPOCH_BYTES,
    MSS_HEADER_BYTES = MSS_LENGTH_OFFSET + MSS_LENGTH_BYTES,
    MSS_KEY_BYTES = 16,
    MSS_IV_BYTES = 16,
    MSS_PAYLOAD_MAX = MFI_SAP_RESPONSE_MAX,
    MSS_REQUEST_MAX = MFI_SAP_REQUEST_SIZE,
    MSS_CHANNEL_FD = 3
};
enum mss_operation { MSS_EXCHANGE = 1, MSS_DECRYPT = 2, MSS_CLOSE = 3 };
enum mss_status { MSS_OK = 0, MSS_INVALID = 1, MSS_STATE = 2, MSS_BACKEND = 3 };
struct mss_header {
    enum mss_operation operation;
    enum mss_status status;
    uint32_t request;
    uint64_t epoch;
    unsigned length;
};
int mss_encode_header(unsigned char out[MSS_HEADER_BYTES], const struct mss_header *);
int mss_decode_header(struct mss_header *, const unsigned char in[MSS_HEADER_BYTES]);
void mss_wipe(void *, size_t);
#endif
