#ifndef WIRELESS_COVERART_TRANSFER_H
#define WIRELESS_COVERART_TRANSFER_H
#include "../../common/iap2/iap2_file_transfer.h"
#include <stddef.h>
#include <stdint.h>
/* Receiver memory policy, not a wire limit. */
#define COVERART_STREAM_MAX_FILE 800000u
#define COVERART_STREAM_MAX_ACTIVE 4u
enum { COVERART_TRANSFER_ACCEPTED = 1, COVERART_TRANSFER_REJECTED = 2 };
enum coverart_transfer_result {
    COVERART_FEED_PENDING,
    COVERART_FEED_SETUP,
    COVERART_FEED_COMPLETE,
    COVERART_FEED_STATUS,
    COVERART_FEED_SHORT_HEADER,
    COVERART_FEED_SETUP_TYPE,
    COVERART_FEED_SIZE_LIMIT,
    COVERART_FEED_UNKNOWN_OPCODE,
    COVERART_FEED_REJECTED_SETUP,
    COVERART_FEED_NO_FIRST,
    COVERART_FEED_SIZE_OVERFLOW,
    COVERART_FEED_ALLOCATION,
    COVERART_FEED_SIGNATURE,
    COVERART_FEED_INCOMPLETE_OR_STALE
};
typedef struct {
    uint8_t *data;
    size_t len, cap;
    uint64_t expected;
    uint32_t order;
    uint8_t session, kind, started;
} coverart_file_t;
typedef struct {
    coverart_file_t files[IAP2_LINK_SESSION_COUNT];
    uint32_t order, last_image_order;
    unsigned have_image_order;
} coverart_stream_t;
enum coverart_transfer_result coverart_transfer_feed(coverart_stream_t *, uint8_t session,
                                                     const uint8_t *, size_t, uint8_t **image,
                                                     size_t *image_len);
void coverart_transfer_reset(coverart_stream_t *);
#endif
