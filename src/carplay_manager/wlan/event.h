#ifndef WLAN_EVENT_H
#define WLAN_EVENT_H
#include "receiver_internal.h"
#include "../session/engine.h"
#include "../../common/async_log.h"
#define RX_EVENT_CSEQ_MAX CP_EVENT_CSEQ_MAX
#define RX_EVENT_CSEQ_RADIX CP_EVENT_CSEQ_RADIX
static inline unsigned receiver_event_next_cseq(struct receiver *r) {
    return cp_session_event_cseq(&r->core);
}
static inline unsigned receiver_event_parse_cseq(const char *p) {
    return cp_event_parse_cseq(p);
}
static inline int receiver_event_emit(void *context, const unsigned char *header, size_t head,
                                      const unsigned char *body, size_t size, uint64_t *boundary) {
    struct receiver *r = context;
    if (!cp_channel_queue(&r->event, header, head) || !cp_channel_queue(&r->event, body, size)) {
        return 0;
    }
    *boundary = r->core.events.written + r->event.tx_n - r->event.tx_at;
    return 1;
}
static inline int receiver_event_queue_command(struct receiver *r, char *header, size_t capacity,
                                               unsigned sequence, size_t size, uint64_t *boundary) {
    return cp_event_queue(header, capacity, sequence, r->writer.bytes, size, receiver_event_emit, r,
                          boundary);
}
#endif
