#ifndef CARPLAY_SESSION_EVENT_H
#define CARPLAY_SESSION_EVENT_H
#include "../airplay/http.h"
#include "../profile/commands.h"
#include <stddef.h>
#include <stdint.h>
/* Local correlation/queue policy, not a claimed AirPlay protocol maximum. */
#define CP_EVENT_COMMAND_HEADER_FORMAT                                                             \
    AP_HTTP_METHOD_POST                                                                            \
    " " WC_PATH " " AP_HTTP_RTSP_VERSION                                                           \
    "\r\nCSeq: %u\r\nContent-Length: %lu\r\nContent-Type: " AP_HTTP_TYPE_BINARY_PLIST "\r\n\r\n"
#define CP_EVENT_CSEQ_MAX UINT32_MAX
#define CP_EVENT_CSEQ_RADIX 10u
#define CP_EVENT_PLAYBACK_HEADER_FORMAT                                                            \
    AP_HTTP_METHOD_POST                                                                            \
    " " WC_PATH " " AP_HTTP_RTSP_VERSION "\r\n" AP_HTTP_HEADER_STREAM_ID                           \
    ": %llu\r\nCSeq: %u\r\nContent-Length: %lu\r\nContent-Type: " AP_HTTP_TYPE_BINARY_PLIST        \
    "\r\n\r\n"
enum cp_event_kind {
    CP_EVENT_COMMAND,
    CP_EVENT_TUNNEL,
    CP_EVENT_VIDEO,
    CP_EVENT_PLAYBACK_PERMISSION,
    CP_EVENT_KINDS
};
struct cp_event_transaction {
    unsigned pending;
    uint64_t deadline, write_end;
};
struct cp_event_state {
    unsigned sequence, exhausted;
    uint64_t written;
    struct cp_event_transaction transaction[CP_EVENT_KINDS];
};
unsigned cp_event_next(struct cp_event_state *);
unsigned cp_event_parse_cseq(const char *);
/* Channel primitive retains its original atomic/plain or append/encrypted
 * queue semantics and returns the absolute physical byte boundary. */
typedef int (*cp_event_emit_fn)(void *, const unsigned char *, size_t, const unsigned char *,
                                size_t, uint64_t *boundary);
enum cp_event_queue_result {
    CP_EVENT_HEADER_ERROR = -1,
    CP_EVENT_QUEUE_ERROR = 0,
    CP_EVENT_QUEUED = 1
};
int cp_event_queue(char *header, size_t capacity, unsigned sequence, const unsigned char *body,
                   size_t size, cp_event_emit_fn, void *, uint64_t *boundary);
/* A correlated Playback V2 response is a new /command on the event socket,
 * not the RTSP acknowledgment of the incoming command. */
int cp_event_queue_playback(char *, size_t capacity, unsigned sequence, uint64_t stream,
                            const unsigned char *, size_t, cp_event_emit_fn, void *, uint64_t *);
/* Every event command completes on its full write (both transports); written()
 * runs once per pending transaction whose write boundary has been reached. */
struct cp_event_delivery_policy {
    int (*written)(void *, enum cp_event_kind);
    const enum cp_event_kind *order;
    unsigned count;
};
int cp_event_delivered(struct cp_event_state *, uint64_t written,
                       const struct cp_event_delivery_policy *, void *);
void cp_event_begin(struct cp_event_transaction *, unsigned sequence, uint64_t boundary);
int cp_event_expired(const struct cp_event_transaction *, uint64_t now);
void cp_event_retire(struct cp_event_transaction *);
#endif
