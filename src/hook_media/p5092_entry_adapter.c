#include "p5092_entry_adapter.h"
#include "entry_protocol.h"

enum {
    FP_STATE_CONTEXT = 0x0c,
    FP_CONTEXT_PENDING = 0x04,
    FP_CONTEXT_BUS = 0x08,
    FP_CONTEXT_PLAYER = 0x0c,
    FP_PENDING_FQN_ID = 0x20,
    FP_PLAYER_ACTIVE_REQUEST = 0x384,
    FP_EVENT_KIND = 8,
    FP_EVENT_CLIENT = 12,
    FP_EVENT_ID = 16,
    FP_PLAYER_SELECTED_ID = 0x578,
    FP_PLAYER_CURRENT_ID = 0x588,
    FP_PLAYER_WRAPPER = 0x590,
    FP_WRAPPER_IMPLEMENTATION = 4,
    FP_DESCRIPTOR_KIND = 0,
    FP_DESCRIPTOR_ID = 8,
    FP_DESCRIPTOR_URL = 16,
    FP_DESCRIPTOR_URL_KIND = 0
};

static uint32_t word(const void *object, size_t offset) {
    const unsigned char *p = (const unsigned char *)object + offset;
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t entry_id(const void *object, size_t offset) {
    return (uint64_t)word(object, offset) | (uint64_t)word(object, offset + 4) << 32;
}
static void *pointer(const void *object, size_t offset) {
    return (void *)(uintptr_t)word(object, offset);
}
static int fileplayer_state(const void *state) {
    static const uint32_t vtables[] = {0x6d34b0, 0x6d3638, 0x6d37a8, 0x6d3918, 0x6d3a88,
                                       0x6d3bf8, 0x6d3d68, 0x6d3ed8, 0x6d4048, 0x6d41b8};
    uint32_t actual = word(state, 0);
    size_t i;
    for (i = 0; i < sizeof(vtables) / sizeof(vtables[0]); i++) {
        if (vtables[i] == actual) {
            return 1;
        }
    }
    return 0;
}

const void *fp_p5092_active_fqn(const void *state, int client, uint64_t *id) {
    const void *context, *player, *pending, *event;
    if (!state || !fileplayer_state(state)) {
        return NULL;
    }
    context = pointer(state, FP_STATE_CONTEXT);
    if (!context) {
        return NULL;
    }
    player = pointer(context, FP_CONTEXT_PLAYER);
    pending = pointer(context, FP_CONTEXT_PENDING);
    event = player ? pointer(player, FP_PLAYER_ACTIVE_REQUEST) : NULL;
    if (!event || !pending || word(event, FP_EVENT_KIND) != FP_REQUEST_FQN ||
        word(event, FP_EVENT_CLIENT) != (uint32_t)client) {
        return NULL;
    }
    *id = entry_id(event, FP_EVENT_ID);
    return *id == entry_id(pending, FP_PENDING_FQN_ID) ? event : NULL;
}

int fp_p5092_capture(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                     const void *wrapper, const void *descriptor) {
    if (!descriptor || word(descriptor, FP_DESCRIPTOR_KIND) != FP_DESCRIPTOR_URL_KIND) {
        fp_lookup_forget(lookup, ops, wrapper);
        return 0;
    }
    return fp_lookup_capture(lookup, ops, wrapper, entry_id(descriptor, FP_DESCRIPTOR_ID),
                             (const unsigned char *)descriptor + FP_DESCRIPTOR_URL);
}

int fp_p5092_query(struct fp_entry_lookup *lookup, const struct fp_lookup_ops *ops,
                   const void *state, int client) {
    const void *context, *pending, *player, *wrapper;
    uint64_t request, counter;
    void *bus;
    if (!state || !fileplayer_state(state)) {
        return 0;
    }
    context = pointer(state, FP_STATE_CONTEXT);
    if (!context) {
        return 0;
    }
    pending = pointer(context, FP_CONTEXT_PENDING);
    player = pointer(context, FP_CONTEXT_PLAYER);
    bus = pointer(context, FP_CONTEXT_BUS);
    if (!pending || !player || !bus) {
        return 0;
    }
    request = entry_id(pending, FP_PENDING_FQN_ID);
    counter = entry_id(player, FP_PLAYER_CURRENT_ID);
    if ((request & FP_ENTRY_FENCE_MASK) == FP_ENTRY_FENCE_TAG && counter < FP_ENTRY_FENCE_TAG &&
        ops->fence_reply) {
        ops->fence_reply(bus, client, request, counter);
        return 1;
    }
    wrapper = pointer(player, FP_PLAYER_WRAPPER);
    if (!wrapper) {
        return 0;
    }
    wrapper = pointer(wrapper, FP_WRAPPER_IMPLEMENTATION);
    if ((request & FP_ENTRY_FENCE_MASK) == FP_ENTRY_ID_TAG ||
        (request & FP_ENTRY_FENCE_MASK) == FP_ENTRY_URL_TAG) {
        return fp_lookup_ticket(lookup, ops, wrapper, counter,
                                entry_id(player, FP_PLAYER_SELECTED_ID), request, bus, client);
    }
    return fp_lookup_reply(lookup, ops, wrapper, counter, entry_id(player, FP_PLAYER_SELECTED_ID),
                           request, bus, client);
}
