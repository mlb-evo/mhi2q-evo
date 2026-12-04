#include "p5092_support.h"
#include <dlfcn.h>
#include <string.h>
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
#include "p5092_support_fingerprint.h"
enum {
    SI_SUPPORT_SINGLETON_ADDRESS = 0x1c5910,
    SI_SUPPORT_STRING_BYTES_ADDRESS = 0x13a288,
    SI_SUPPORT_STRING_DESTROY_ADDRESS = 0x13a800,
    SI_SUPPORT_ALLOWED_ADDRESS = 0x1693b0,
    SI_SUPPORT_BLACKLIST_ADDRESS = 0x16a348,
    SI_SUPPORT_UTIL_UTF8 = 0,
    SI_SUPPORT_UTIL_SET,
    SI_SUPPORT_UTIL_MD5_CONSTRUCT,
    SI_SUPPORT_UTIL_MD5_DESTROY,
    SI_SUPPORT_UTIL_MD5_UPDATE,
    SI_SUPPORT_UTIL_MD5_DIGEST,
    SI_SUPPORT_UTIL_STRING_CONSTRUCT,
    SI_SUPPORT_UTIL_COUNT = 7
};
typedef char support_export_count_must_match
    [sizeof(util_support_checks) / sizeof(util_support_checks[0]) == SI_SUPPORT_UTIL_COUNT ? 1
                                                                                           : -1];
#endif
int si_p5092_support_prepare(struct si_p5092_support *api, void *libutil) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    struct si_p5092_support candidate;
    void *symbols[SI_SUPPORT_UTIL_COUNT];
    uintptr_t base = 0, address;
    void *singleton;
    size_t i;
    if (!api || !libutil)
        return 0;
    singleton =
        dlsym(RTLD_DEFAULT, "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE");
    if ((uintptr_t)singleton != SI_SUPPORT_SINGLETON_ADDRESS)
        return 0;
    for (i = 0; i < sizeof(si_support_checks) / sizeof(si_support_checks[0]); i++) {
        if (memcmp((const void *)si_support_checks[i].address, si_support_checks[i].bytes,
                   si_support_checks[i].size))
            return 0;
    }
    for (i = 0; i < SI_SUPPORT_UTIL_COUNT; i++) {
        symbols[i] = dlsym(libutil, util_support_checks[i].symbol);
        address = (uintptr_t)symbols[i];
        if (!address || (address & 3) || address < util_support_checks[i].offset)
            return 0;
        if (!i)
            base = address - util_support_checks[i].offset;
        if (address - util_support_checks[i].offset != base ||
            memcmp(symbols[i], util_support_checks[i].bytes, util_support_checks[i].size))
            return 0;
    }
    memset(&candidate, 0, sizeof(candidate));
    *(void **)(&candidate.strings.utf8) = symbols[SI_SUPPORT_UTIL_UTF8];
    *(void **)(&candidate.strings.set) = symbols[SI_SUPPORT_UTIL_SET];
    candidate.strings.bytes =
        (const unsigned char *(*)(const void *, unsigned))SI_SUPPORT_STRING_BYTES_ADDRESS;
    candidate.strings.destroy = (void (*)(void *))SI_SUPPORT_STRING_DESTROY_ADDRESS;
    candidate.queries.allowed =
        (unsigned (*)(void *, unsigned, unsigned))SI_SUPPORT_ALLOWED_ADDRESS;
    candidate.queries.blacklisted =
        (unsigned (*)(void *, unsigned, unsigned, unsigned))SI_SUPPORT_BLACKLIST_ADDRESS;
    *(void **)(&candidate.md5.construct) = symbols[SI_SUPPORT_UTIL_MD5_CONSTRUCT];
    *(void **)(&candidate.md5.destroy) = symbols[SI_SUPPORT_UTIL_MD5_DESTROY];
    *(void **)(&candidate.md5.update) = symbols[SI_SUPPORT_UTIL_MD5_UPDATE];
    *(void **)(&candidate.md5.digest) = symbols[SI_SUPPORT_UTIL_MD5_DIGEST];
    *(void **)(&candidate.string_construct) = symbols[SI_SUPPORT_UTIL_STRING_CONSTRUCT];
    *api = candidate;
    return 1;
#else
    (void)api;
    (void)libutil;
    return 0;
#endif
}
