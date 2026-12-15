#include "../src/hook_media/p5092_entry_adapter.h"

/* ARM emulator only. These callback addresses belong to its synthetic memory,
 * not the firmware, so this library must never be preloaded or packaged. */
static struct fp_entry_lookup lookup;
static const struct fp_lookup_ops ops = {
    (void (*)(struct fp_native_string *, const void *))0x500f100,
    (void (*)(struct fp_native_string *))0x500f104,
    (void (*)(void *, int, uint64_t, const struct fp_native_string *))0x3329d8,
    (void (*)(void *, int, uint64_t, uint64_t))0x500f108};

int fp_test_capture(const void *wrapper, const void *descriptor) {
    return fp_p5092_capture(&lookup, &ops, wrapper, descriptor);
}
int fp_test_query(const void *state, int client) {
    return fp_p5092_query(&lookup, &ops, state, client);
}
void fp_test_clear(void) {
    fp_lookup_clear(&lookup, &ops);
}
