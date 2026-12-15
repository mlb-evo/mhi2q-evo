#ifndef P5092_ENTRY_LOOKUP_H
#define P5092_ENTRY_LOOKUP_H

#include <stddef.h>
#include <stdint.h>

/* Offline bridge kernel. The future hook must serialize capture/query/clear.
 * Capture at track submission, never from a pending setPlaybackURL argument.
 * Native pointers and retained strings stay inside media, not on the wire. */
enum { FP_LOOKUP_CAPACITY = 8 };

struct fp_native_string {
    void *storage;
    void *value;
};
#if defined(__QNXNTO__)
typedef char fp_string_must_match_p5092[(sizeof(struct fp_native_string) == 8) ? 1 : -1];
#endif

struct fp_lookup_ops {
    void (*create_string)(struct fp_native_string *out, const void *unicode_url);
    void (*drop_string)(struct fp_native_string *value);
    /* P5092 ARM: bus r0, client r1, ID r2/r3, string pointer on stack. */
    void (*reply)(void *bus, int client, uint64_t id, const struct fp_native_string *url);
    /* Optional private counter fence; no URL is returned or retained. */
    void (*fence_reply)(void *bus, int client, uint64_t request, uint64_t counter);
};

struct fp_lookup_slot {
    const void *wrapper;
    uint64_t id;
    struct fp_native_string url;
};

struct fp_entry_lookup {
    struct fp_lookup_slot slots[FP_LOOKUP_CAPACITY];
    /* One private snapshot ticket per physical wrapper and DSI client. */
    struct {
        const void *wrapper;
        void *bus;
        uint64_t nonce, id;
        int client;
    } tickets[FP_LOOKUP_CAPACITY];
};

/* Zero-initialize before use. An exhausted table refuses a new wrapper. */
int fp_lookup_capture(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                      const void *wrapper, uint64_t id, const void *unicode_url);
/* Both IDs must be read from the same native player that owns wrapper. */
int fp_lookup_reply(const struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                    const void *wrapper, uint64_t current_id, uint64_t selected_id,
                    uint64_t requested_id, void *bus, int client);
/* Private two-step lookup: snapshot the confirmed ID, then redeem the same
 * nonce for its URL. Replies echo request tokens, never a reusable native ID. */
int fp_lookup_ticket(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                     const void *wrapper, uint64_t current_id, uint64_t selected_id,
                     uint64_t request, void *bus, int client);
void fp_lookup_forget(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                      const void *wrapper);
void fp_lookup_clear(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops);

#endif
