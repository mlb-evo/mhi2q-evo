#include "event.h"
#include "../airplay/http.h"
#include "../profile/commands.h"
#include <stdio.h>
unsigned cp_event_next(struct cp_event_state *state) {
    if (state->sequence == CP_EVENT_CSEQ_MAX) {
        return 0;
    }
    return ++state->sequence;
}
unsigned cp_event_parse_cseq(const char *text) {
    unsigned sequence = 0;
    if (!text || !*text) {
        return 0;
    }
    for (; *text; ++text) {
        if (*text < '0' || *text > '9') {
            return 0;
        }
        unsigned digit = (unsigned)(*text - '0');
        if (sequence > (CP_EVENT_CSEQ_MAX - digit) / CP_EVENT_CSEQ_RADIX) {
            return 0;
        }
        sequence = sequence * CP_EVENT_CSEQ_RADIX + digit;
    }
    return sequence;
}
int cp_event_queue(char *header, size_t capacity, unsigned sequence, const unsigned char *body,
                   size_t size, cp_event_emit_fn emit, void *context, uint64_t *boundary) {
    int n =
        snprintf(header, capacity, CP_EVENT_COMMAND_HEADER_FORMAT, sequence, (unsigned long)size);
    if (n < 0 || (size_t)n >= capacity) {
        return CP_EVENT_HEADER_ERROR;
    }
    return emit(context, (const unsigned char *)header, (size_t)n, body, size, boundary)
               ? CP_EVENT_QUEUED
               : CP_EVENT_QUEUE_ERROR;
}
int cp_event_queue_playback(char *header, size_t capacity, unsigned sequence, uint64_t stream,
                            const unsigned char *body, size_t size, cp_event_emit_fn emit,
                            void *context, uint64_t *boundary) {
    if (!sequence || !stream) {
        return CP_EVENT_HEADER_ERROR;
    }
    int n = snprintf(header, capacity, CP_EVENT_PLAYBACK_HEADER_FORMAT, (unsigned long long)stream,
                     sequence, (unsigned long)size);
    if (n < 0 || (size_t)n >= capacity) {
        return CP_EVENT_HEADER_ERROR;
    }
    return emit(context, (const unsigned char *)header, (size_t)n, body, size, boundary)
               ? CP_EVENT_QUEUED
               : CP_EVENT_QUEUE_ERROR;
}
void cp_event_begin(struct cp_event_transaction *transaction, unsigned sequence,
                    uint64_t boundary) {
    transaction->pending = sequence;
    transaction->write_end = boundary;
    transaction->deadline = 0;
}
int cp_event_expired(const struct cp_event_transaction *transaction, uint64_t now) {
    return transaction->deadline && now >= transaction->deadline;
}
void cp_event_retire(struct cp_event_transaction *transaction) {
    transaction->pending = 0;
    transaction->deadline = transaction->write_end = 0;
}
int cp_event_delivered(struct cp_event_state *state, uint64_t written,
                       const struct cp_event_delivery_policy *policy, void *context) {
    state->written = written;
    for (unsigned i = 0; i < policy->count; ++i) {
        enum cp_event_kind kind = policy->order[i];
        const struct cp_event_transaction *transaction = &state->transaction[kind];
        if (transaction->pending && written >= transaction->write_end &&
            !policy->written(context, kind)) {
            return 0;
        }
    }
    return 1;
}
