#include "../src/common/mfi/mfi_sap_session_protocol.h"
#include <assert.h>
#include <string.h>
int main(void) {
    /* Independent literal private IPC vector, not encoder-produced bytes. */
    const unsigned char vector[] = {'M', 'S', 'S', '1', 1, 2, 0, 0, 1, 2, 3, 4,
                                    1,   2,   3,   4,   5, 6, 7, 8, 0, 0, 0, 16};
    unsigned char encoded[MSS_HEADER_BYTES];
    struct mss_header h = {MSS_DECRYPT, MSS_OK, 0x01020304, UINT64_C(0x0102030405060708), 16}, d;
    assert(mss_encode_header(encoded, &h));
    assert(sizeof(vector) == sizeof(encoded) && !memcmp(encoded, vector, sizeof(vector)));
    assert(mss_decode_header(&d, vector) && d.operation == h.operation && d.epoch == h.epoch &&
           d.request == h.request && d.length == h.length);
    encoded[MSS_VERSION_OFFSET] = 2;
    assert(!mss_decode_header(&d, encoded));
    memcpy(encoded, vector, sizeof(encoded));
    encoded[MSS_OPERATION_OFFSET] = 0;
    assert(!mss_decode_header(&d, encoded));
    h.length = MSS_PAYLOAD_MAX + 1;
    assert(!mss_encode_header(encoded, &h));
    h.length = 16;
    h.epoch = 0;
    assert(!mss_encode_header(encoded, &h));
    return 0;
}
