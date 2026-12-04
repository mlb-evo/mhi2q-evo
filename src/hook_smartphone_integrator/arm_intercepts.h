#ifndef SI_ARM_INTERCEPTS_H
#define SI_ARM_INTERCEPTS_H
#include <stddef.h>
#include <stdint.h>

enum {
    SI_ARM_ENTRY_WORDS = 2,
    SI_ARM_TRAMPOLINE_WORDS = 8,
    SI_ARM_WORD_BYTES = 4,
    SI_ARM_ENTRY_BYTES = SI_ARM_ENTRY_WORDS * SI_ARM_WORD_BYTES,
    SI_ARM_TRAMPOLINE_BYTES = SI_ARM_TRAMPOLINE_WORDS * SI_ARM_WORD_BYTES,
    SI_ARM_LOAD_PC_LITERAL = 0xe51ff004u,
    SI_ARM_INTERCEPT_LIMIT = 32
};
struct si_arm_intercept {
    uint32_t source, target, trampoline;
    const unsigned char *expected;
    size_t size;
};
struct si_arm_patch_ops {
    int (*read)(void *context, uint32_t address, void *bytes, size_t size);
    int (*write)(void *context, uint32_t address, const void *bytes, size_t size);
    int (*protect)(void *context, uint32_t address, size_t size, unsigned writable);
    int (*sync)(void *context, uint32_t address, size_t size);
};
enum si_arm_patch_result {
    SI_ARM_PATCH_FATAL = -1, /* Rollback/protection/cache failure: must not enter SI main. */
    SI_ARM_PATCH_REJECTED = 0,
    SI_ARM_PATCH_APPLIED = 1
};
/* Only reviewed P5092 entry prefixes are supported. Three known PC-relative
 * literal loads are relocated using a gated original literal. No general ARM
 * instruction relocation. Full expected body is checked before any mutation.
 * Caller must gate the executable mapping before fixed-address reads and run
 * before SI main/workers. Never use to install/uninstall on a running SI.
 * Trampoline storage must already be mapped RW and remain alive permanently.
 * protect(...,0) means RX; sync must flush both data and instruction caches.
 * A preflight rejection leaves the image untouched. After an installation
 * failure, REJECTED means every touched entry is restored and RX. On FATAL
 * terminate before SI main.
 * Callbacks may fail after partial work; rollback includes the failing write.
 */
int si_arm_intercepts_apply(const struct si_arm_intercept *patches, size_t count,
                            const struct si_arm_patch_ops *ops, void *context);
#endif
