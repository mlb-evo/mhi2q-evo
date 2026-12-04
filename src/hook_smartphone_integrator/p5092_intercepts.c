#include "p5092_intercepts.h"
#include "../common/async_log.h"
#include <errno.h>
#include <dlfcn.h>
#include <string.h>
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
#include <sys/mman.h>
#include <unistd.h>
#include "p5092_intercepts_fingerprint.h"
typedef char intercept_count_must_match
    [sizeof(si_intercept_bodies) / sizeof(si_intercept_bodies[0]) == SI_INTERCEPT_COUNT ? 1 : -1];

enum { SI_INTERCEPT_SINGLETON_ADDRESS = 0x1c5910 };
struct memory_ops {
    size_t page_size;
};
static int read_bytes(void *context, uint32_t address, void *bytes, size_t size) {
    (void)context;
    memcpy(bytes, (const void *)(uintptr_t)address, size);
    return 1;
}
static int write_bytes(void *context, uint32_t address, const void *bytes, size_t size) {
    (void)context;
    memcpy((void *)(uintptr_t)address, bytes, size);
    return 1;
}
static int protect_bytes(void *context, uint32_t address, size_t size, unsigned writable) {
    const struct memory_ops *memory = context;
    uintptr_t start = address - address % memory->page_size;
    size_t length =
        (address - start + size + memory->page_size - 1) / memory->page_size * memory->page_size;
    int result =
        mprotect((void *)start, length, PROT_READ | PROT_EXEC | (writable ? PROT_WRITE : 0));
    if (result != 0) {
        int error = errno;
        cp_log_printf("[si-wireless] patch mprotect failed address=0x%08x page=0x%08x bytes=%u "
                      "writable=%u errno=%d\n",
                      address, (unsigned)start, (unsigned)length, writable, error);
    }
    return result == 0;
}
static int sync_bytes(void *context, uint32_t address, size_t size) {
    const struct memory_ops *memory = context;
    uintptr_t start = address - address % memory->page_size;
    size_t length =
        (address - start + size + memory->page_size - 1) / memory->page_size * memory->page_size;
    /* QNX 6.5 sys/mman.h: explicitly request data + executable cache handling. */
    int result = msync((void *)start, length, MS_SYNC | MS_CACHE_ONLY | MS_INVALIDATE_ICACHE);
    if (result != 0) {
        int error = errno;
        cp_log_printf(
            "[si-wireless] patch msync failed address=0x%08x page=0x%08x bytes=%u errno=%d\n",
            address, (unsigned)start, (unsigned)length, error);
    }
    return result == 0;
}
#endif
int si_p5092_intercepts_install(const uint32_t targets[SI_INTERCEPT_COUNT],
                                uint32_t originals[SI_INTERCEPT_COUNT]) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    struct si_arm_intercept patches[SI_INTERCEPT_COUNT];
    const struct si_arm_patch_ops ops = {read_bytes, write_bytes, protect_bytes, sync_bytes};
    struct memory_ops memory;
    void *arena;
    void *singleton;
    long page_size;
    size_t i;
    int result;
    if (!targets || !originals)
        return SI_ARM_PATCH_REJECTED;
    /* The symbol itself exists before its instance. Never dereference it here. */
    singleton =
        dlsym(RTLD_DEFAULT, "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE");
    if ((uintptr_t)singleton != SI_INTERCEPT_SINGLETON_ADDRESS)
        return SI_ARM_PATCH_REJECTED;
    page_size = sysconf(_SC_PAGESIZE);
    if (page_size < SI_INTERCEPT_COUNT * SI_ARM_TRAMPOLINE_BYTES)
        return SI_ARM_PATCH_REJECTED;
    memory.page_size = (size_t)page_size;
    arena = mmap(NULL, memory.page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (arena == MAP_FAILED)
        return SI_ARM_PATCH_REJECTED;
    for (i = 0; i < SI_INTERCEPT_COUNT; i++) {
        patches[i].source = si_intercept_bodies[i].address;
        patches[i].target = targets[i];
        patches[i].trampoline = (uint32_t)(uintptr_t)arena + i * SI_ARM_TRAMPOLINE_BYTES;
        patches[i].expected = si_intercept_bodies[i].bytes;
        patches[i].size = si_intercept_bodies[i].size;
    }
    result = si_arm_intercepts_apply(patches, SI_INTERCEPT_COUNT, &ops, &memory);
    if (result == SI_ARM_PATCH_APPLIED) {
        for (i = 0; i < SI_INTERCEPT_COUNT; i++)
            originals[i] = patches[i].trampoline;
    } else if (result == SI_ARM_PATCH_REJECTED) {
        munmap(arena, memory.page_size);
    }
    /* FATAL retains the arena: an entry may still route there until termination. */
    return result;
#else
    (void)targets;
    (void)originals;
    return SI_ARM_PATCH_REJECTED;
#endif
}

int si_p5092_host_readonly(uint32_t address, size_t size) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    struct memory_ops memory;
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
        return 0;
    memory.page_size = (size_t)page_size;
    return protect_bytes(&memory, address, size, 0);
#else
    (void)address;
    (void)size;
    return 0;
#endif
}
