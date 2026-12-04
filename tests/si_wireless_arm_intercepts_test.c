#include "../src/hook_smartphone_integrator/arm_intercepts.h"
#include <assert.h>
#include <string.h>

#define IMAGE_SIZE 0x200000
static unsigned char image[IMAGE_SIZE], original[IMAGE_SIZE];
static unsigned calls, fail_at, fail_again, wrote_entry;
static int step(void) {
    calls++;
    return calls != fail_at && calls != fail_again;
}
static int read_bytes(void *ctx, uint32_t address, void *bytes, size_t size) {
    assert(ctx == image && address + size <= sizeof(image));
    memcpy(bytes, image + address, size);
    return 1;
}
static int write_bytes(void *ctx, uint32_t address, const void *bytes, size_t size) {
    assert(ctx == image && address + size <= sizeof(image));
    if (address == 0x13e7a0 || address == 0x165380)
        wrote_entry++;
    /* Deliberately partial write on failure to exercise rollback. */
    if (!step()) {
        memcpy(image + address, bytes, size / 2);
        return 0;
    }
    memcpy(image + address, bytes, size);
    return 1;
}
static int protect_bytes(void *ctx, uint32_t address, size_t size, unsigned writable) {
    assert(ctx == image && address + size <= sizeof(image) && writable <= 1);
    return step();
}
static int sync_bytes(void *ctx, uint32_t address, size_t size) {
    assert(ctx == image && address + size <= sizeof(image));
    return step();
}
int main(void) {
    static const uint32_t creator[] = {0xe59030fc, 0xe92d4070};
    static const uint32_t connect[] = {0xe3520003, 0xe92d4070};
    struct si_arm_patch_ops ops = {read_bytes, write_bytes, protect_bytes, sync_bytes};
    struct si_arm_intercept patches[] = {{0x13e7a0, 0x1e0000, 0x1f0000, original + 0x13e7a0, 0xc0},
                                         {0x165380, 0x1e0040, 0x1f0020, original + 0x165380, 0x30}};
    unsigned n, successful_calls;
    uint32_t code[SI_ARM_TRAMPOLINE_WORDS];
    memset(original, 0xa5, sizeof(original));
    memcpy(original + patches[0].source, creator, sizeof(creator));
    memcpy(original + patches[1].source, connect, sizeof(connect));
    memcpy(image, original, sizeof(image));
    assert(si_arm_intercepts_apply(patches, 2, &ops, image) == SI_ARM_PATCH_APPLIED);
    successful_calls = calls;
    memcpy(code, image + patches[0].trampoline, sizeof(code));
    assert(code[0] == creator[0] && code[1] == creator[1] && code[2] == 0xe51ff004 &&
           code[3] == 0x13e7a8);
    memcpy(code, image + patches[1].source, SI_ARM_ENTRY_BYTES);
    assert(code[0] == 0xe51ff004 && code[1] == patches[1].target);
    /* Every installation callback failure leaves original executable entries. */
    for (n = 1; n <= successful_calls; n++) {
        memcpy(image, original, sizeof(image));
        calls = wrote_entry = 0;
        fail_at = n;
        assert(si_arm_intercepts_apply(patches, 2, &ops, image) == SI_ARM_PATCH_REJECTED);
        assert(!memcmp(image + patches[0].source, creator, sizeof(creator)));
        assert(!memcmp(image + patches[1].source, connect, sizeof(connect)));
    }
    /* A refused first writable page is untouched even if retry would fail. */
    memcpy(image, original, sizeof(image));
    calls = 0;
    fail_at = 7;
    fail_again = 8;
    assert(si_arm_intercepts_apply(patches, 2, &ops, image) == SI_ARM_PATCH_REJECTED);
    assert(calls == 7 && !memcmp(image + patches[0].source, creator, sizeof(creator)));
    /* A partial entry write followed by refused restoration is genuinely fatal. */
    memcpy(image, original, sizeof(image));
    calls = 0;
    fail_at = 8;
    fail_again = 9;
    assert(si_arm_intercepts_apply(patches, 2, &ops, image) == SI_ARM_PATCH_FATAL);
    fail_at = fail_again = 0;
    calls = wrote_entry = 0;
    memcpy(image, original, sizeof(image));
    image[patches[0].source + 80] ^= 1;
    assert(si_arm_intercepts_apply(patches, 2, &ops, image) == SI_ARM_PATCH_REJECTED);
    assert(!calls && !wrote_entry);
    memcpy(image, original, sizeof(image));
    patches[1].trampoline = patches[0].trampoline + 4;
    assert(si_arm_intercepts_apply(patches, 2, &ops, image) == SI_ARM_PATCH_REJECTED);
    assert(!calls);
    return 0;
}
