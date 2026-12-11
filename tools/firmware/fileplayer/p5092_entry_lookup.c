#include "p5092_entry_lookup.h"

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

void fp_lookup_forget(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                      const void *wrapper) {
    size_t i;
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        if (lookup->slots[i].wrapper == wrapper) {
            release(&lookup->slots[i], ops);
        }
    }
}

void fp_lookup_clear(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops) {
    size_t i;
    for (i = 0; i < FP_LOOKUP_CAPACITY; i++) {
        release(&lookup->slots[i], ops);
    }
}
