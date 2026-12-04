#include "mfi_sap_session_protocol.h"
#include <string.h>
static void put(unsigned char *p, uint64_t value, unsigned bytes) {
    while (bytes) {
        p[--bytes] = (unsigned char)value;
        value >>= MSS_BYTE_BITS;
    }
}
static uint64_t get(const unsigned char *p, unsigned bytes) {
    uint64_t value = 0;
    while (bytes--)
        value = (value << MSS_BYTE_BITS) | *p++;
    return value;
}
static int valid(const struct mss_header *h) {
    return h->operation >= MSS_EXCHANGE && h->operation <= MSS_CLOSE && h->status >= MSS_OK &&
           h->status <= MSS_BACKEND && h->request && h->epoch && h->length <= MSS_PAYLOAD_MAX;
}
int mss_encode_header(unsigned char out[MSS_HEADER_BYTES], const struct mss_header *h) {
    if (!out || !h || !valid(h))
        return 0;
    memcpy(out, MSS_MAGIC, MSS_MAGIC_BYTES);
    out[MSS_VERSION_OFFSET] = MSS_VERSION;
    out[MSS_OPERATION_OFFSET] = (unsigned char)h->operation;
    put(out + MSS_STATUS_OFFSET, h->status, MSS_REQUEST_OFFSET - MSS_STATUS_OFFSET);
    put(out + MSS_REQUEST_OFFSET, h->request, MSS_EPOCH_OFFSET - MSS_REQUEST_OFFSET);
    put(out + MSS_EPOCH_OFFSET, h->epoch, MSS_LENGTH_OFFSET - MSS_EPOCH_OFFSET);
    put(out + MSS_LENGTH_OFFSET, h->length, MSS_HEADER_BYTES - MSS_LENGTH_OFFSET);
    return 1;
}
int mss_decode_header(struct mss_header *h, const unsigned char in[MSS_HEADER_BYTES]) {
    if (!h || !in || memcmp(in, MSS_MAGIC, MSS_MAGIC_BYTES) ||
        in[MSS_VERSION_OFFSET] != MSS_VERSION)
        return 0;
    h->operation = (enum mss_operation)in[MSS_OPERATION_OFFSET];
    h->status =
        (enum mss_status)get(in + MSS_STATUS_OFFSET, MSS_REQUEST_OFFSET - MSS_STATUS_OFFSET);
    h->request = (uint32_t)get(in + MSS_REQUEST_OFFSET, MSS_EPOCH_OFFSET - MSS_REQUEST_OFFSET);
    h->epoch = get(in + MSS_EPOCH_OFFSET, MSS_LENGTH_OFFSET - MSS_EPOCH_OFFSET);
    h->length = (unsigned)get(in + MSS_LENGTH_OFFSET, MSS_HEADER_BYTES - MSS_LENGTH_OFFSET);
    return valid(h);
}
void mss_wipe(void *p, size_t n) {
    volatile unsigned char *bytes = p;
    while (n--)
        *bytes++ = 0;
}
