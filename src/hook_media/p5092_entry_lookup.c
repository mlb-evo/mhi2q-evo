#include "p5092_entry_lookup.h"
#include "entry_protocol.h"

static void release(struct fp_lookup_slot *slot, const struct fp_lookup_ops *ops) {
    if (slot->url.storage || slot->url.value) {
        ops->drop_string(&slot->url);
    }
    slot->url.storage = NULL;
    slot->url.value = NULL;
    slot->wrapper = NULL;
    slot->id = 0;
}

int fp_lookup_capture(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                      const void *wrapper, uint64_t id, const void *unicode_url) {
    struct fp_lookup_slot *slot = NULL;
    size_t i;
    if (!wrapper) {
        return 0;
    }
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        if (lookup->slots[i].wrapper == wrapper) {
            slot = &lookup->slots[i];
            break;
        }
        if (!lookup->slots[i].wrapper && !slot) {
            slot = &lookup->slots[i];
        }
    }
    if (!slot) {
        return 0;
    }
    /* Even a failed replacement must retire the old tuple. */
    release(slot, ops);
    if (!unicode_url) {
        return 0;
    }
    ops->create_string(&slot->url, unicode_url);
    if (!slot->url.storage || !slot->url.value) {
        release(slot, ops);
        return 0;
    }
    slot->id = id;
    slot->wrapper = wrapper;
    return 1;
}

int fp_lookup_reply(const struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                    const void *wrapper, uint64_t current_id, uint64_t selected_id,
                    uint64_t requested_id, void *bus, int client) {
    size_t i;
    if (!wrapper || !bus || current_id != selected_id || current_id != requested_id) {
        return 0;
    }
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        const struct fp_lookup_slot *slot = &lookup->slots[i];
        if (slot->wrapper == wrapper && slot->id == requested_id && slot->url.storage &&
            slot->url.value) {
            ops->reply(bus, client, requested_id, &slot->url);
            return 1;
        }
    }
    return 0;
}

int fp_lookup_ticket(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                     const void *wrapper, uint64_t current_id, uint64_t selected_id,
                     uint64_t request, void *bus, int client) {
    const struct fp_lookup_slot *pair = NULL;
    size_t i, ticket = FP_LOOKUP_CAPACITY;
    uint64_t kind = request & FP_ENTRY_FENCE_MASK, nonce = request & FP_ENTRY_NONCE_MASK;
    if (!wrapper || !bus || current_id != selected_id || current_id >= FP_ENTRY_FENCE_TAG ||
        !nonce || (kind != FP_ENTRY_ID_TAG && kind != FP_ENTRY_URL_TAG)) {
        return 0;
    }
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        if (lookup->slots[i].wrapper == wrapper && lookup->slots[i].id == current_id &&
            lookup->slots[i].url.storage && lookup->slots[i].url.value) {
            pair = &lookup->slots[i];
        }
        if (lookup->tickets[i].wrapper == wrapper && lookup->tickets[i].client == client &&
            lookup->tickets[i].bus == bus) {
            ticket = i;
        }
    }
    if (kind == FP_ENTRY_ID_TAG) {
        if (!pair || !ops->fence_reply) {
            return 0;
        }
        if (ticket == FP_LOOKUP_CAPACITY) {
            for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
                if (!lookup->tickets[i].wrapper) {
                    ticket = i;
                    break;
                }
            }
        }
        if (ticket == FP_LOOKUP_CAPACITY) {
            return 0;
        }
        lookup->tickets[ticket].wrapper = wrapper;
        lookup->tickets[ticket].bus = bus;
        lookup->tickets[ticket].client = client;
        lookup->tickets[ticket].nonce = nonce;
        lookup->tickets[ticket].id = current_id;
        ops->fence_reply(bus, client, request, current_id);
        return 1;
    }
    if (ticket == FP_LOOKUP_CAPACITY || lookup->tickets[ticket].nonce != nonce) {
        return 0;
    }
    /* Consume before replying; a replacement/new client cannot reuse a ticket. */
    lookup->tickets[ticket].wrapper = NULL;
    if (!pair || lookup->tickets[ticket].id != current_id) {
        return 0;
    }
    ops->reply(bus, client, request, &pair->url);
    return 1;
}

void fp_lookup_forget(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                      const void *wrapper) {
    size_t i;
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        if (lookup->slots[i].wrapper == wrapper) {
            release(&lookup->slots[i], ops);
        }
        if (lookup->tickets[i].wrapper == wrapper) {
            lookup->tickets[i].wrapper = NULL;
        }
    }
}

void fp_lookup_clear(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops) {
    size_t i;
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        release(&lookup->slots[i], ops);
        lookup->tickets[i].wrapper = NULL;
    }
}
