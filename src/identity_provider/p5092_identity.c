/* P5092 libutil ABI adapter. Own objects, no DIO process/address-space access.
 * Keep in a separate helper: firmware assertions/exceptions cannot unwind
 * through btstack, and the native alarm bounds config/device I/O. */
#define _POSIX_C_SOURCE 200809L
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../common/iap2/iap2_identity.h"
#include "identity_util_fingerprint.h"

#define P5092_UTIL_PATH "/eso/lib/libutil.so"
#define P5092_SERIAL_PATH "/dev/nvsku/serial_num"
enum {
    PROVIDER_WORDS = 7,
    PROVIDER_ROOT_WORD = 2,
    PROVIDER_LOAD_STRATEGY_DEFAULT = 0,
    PROVIDER_JSON_TOKEN_HINT = 500,
    MD5_ENGINE_WORDS = 26,
    SERIAL_READ_LIMIT_BYTES = 255,
    VALUE_INDEX_SLOT = 0x14 / 4,
    VALUE_STRING_GET_SLOT = 0x34 / 4,
    VALUE_IS_STRING_SLOT = 0x4c / 4
};
typedef char require_arm_pointer[sizeof(void *) == 4 ? 1 : -1];
struct ipl_string {
    unsigned capacity, size;
    char *data;
};
struct ipl_digest {
    unsigned size;
    unsigned char *data;
    unsigned capacity;
};
union provider_object {
    uint64_t align;
    uint32_t words[PROVIDER_WORDS];
};
union md5_object {
    uint64_t align;
    uint32_t words[MD5_ENGINE_WORDS];
};

static int fail(const char *stage) {
    fprintf(stderr, "identity_provider stage=%s errno=%d\n", stage, errno);
    return 0;
}
static int util_matches(void) {
    unsigned char buffer[4096];
    uint32_t crc = UINT32_MAX;
    size_t total = 0, i;
    unsigned bit;
    ssize_t got;
    int fd = open(P5092_UTIL_PATH, O_RDONLY);
    if (fd < 0)
        return fail("util_open");
    for (;;) {
        got = read(fd, buffer, sizeof(buffer));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        total += (size_t)got;
        if (total > P5092_UTIL_FILE_BYTES)
            break;
        for (i = 0; i < (size_t)got; ++i) {
            crc ^= buffer[i];
            for (bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0);
        }
    }
    close(fd);
    if (got < 0 || total != P5092_UTIL_FILE_BYTES || (crc ^ UINT32_MAX) != P5092_UTIL_FILE_CRC32)
        return fail("util_fingerprint");
    return 1;
}
static void *child(void *value, const char *key) {
    void **vtable;
    void *(*lookup)(const void *, const char *);
    if (!value)
        return NULL;
    vtable = *(void ***)value;
    lookup = (void *(*)(const void *, const char *))vtable[VALUE_INDEX_SLOT];
    return lookup(value, key);
}
static int string_value(void *parent, const char *key, char *out, size_t cap) {
    struct ipl_string text = {0, 0, NULL};
    void *value = child(parent, key);
    void **vtable;
    int (*is_string)(const void *);
    int (*get)(const void *, struct ipl_string *);
    int okay;
    if (!value)
        return 0;
    vtable = *(void ***)value;
    is_string = (int (*)(const void *))vtable[VALUE_IS_STRING_SLOT];
    get = (int (*)(const void *, struct ipl_string *))vtable[VALUE_STRING_GET_SLOT];
    if (!is_string(value))
        return 0;
    /* libutil get returns status 0 on success; IPL string allocation is malloc.
     * Verified ValueString::get and BCFValue::get, virtual slot 0x34. */
    okay = get(value, &text) == 0 && text.data && text.size && text.size < cap &&
           !memchr(text.data, 0, text.size) && text.data[text.size] == 0;
    if (okay)
        memcpy(out, text.data, text.size + 1u);
    free(text.data);
    return okay;
}
int p5092_identity_load(struct iap2_identity_values *values) {
    union provider_object provider;
    union md5_object md5;
    void *lib, *root, *identification;
    void (*construct_provider)(void *, const char *, const char *, unsigned, unsigned);
    void (*destroy_provider)(void *);
    void (*construct_md5)(void *), (*destroy_md5)(void *);
    void (*update_md5)(void *, const void *, unsigned);
    const struct ipl_digest *(*digest_md5)(void *);
    const struct ipl_digest *digest;
    unsigned char serial[SERIAL_READ_LIMIT_BYTES];
    ssize_t got;
    int fd, okay = 0;
    size_t i;
    static const char hex[] = "0123456789abcdef";
    memset(values, 0, sizeof(*values));
    if (!util_matches())
        return 0;
    lib = dlopen(P5092_UTIL_PATH, RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        return fail("util_load");
#define SYMBOL(variable, name)                                                                     \
    do {                                                                                           \
        *(void **)(&(variable)) = dlsym(lib, name);                                                \
        if (!(variable))                                                                           \
            goto symbols;                                                                          \
    } while (0)
    SYMBOL(construct_provider, "_ZN4util6config8ProviderC1EPKcS3_jNS1_12LoadStrategyE");
    SYMBOL(destroy_provider, "_ZN4util6config8ProviderD1Ev");
    SYMBOL(construct_md5, "_ZN4util9MD5EngineC1Ev");
    SYMBOL(destroy_md5, "_ZN4util9MD5EngineD1Ev");
    SYMBOL(update_md5, "_ZN4util9MD5Engine10updateImplEPKvj");
    SYMBOL(digest_md5, "_ZN4util9MD5Engine6digestEv");
#undef SYMBOL
    memset(&provider, 0, sizeof(provider));
    /* Match the recorded production namespace default, without reading DIO env.
     * Explicit namespace FILE/DIR overrides remain authoritative. */
    if (!getenv("IPL_CONFIG_DIR_DIO_MANAGER") &&
        setenv("IPL_CONFIG_DIR_DIO_MANAGER", "/etc/eso/production", 0)) {
        fail("config_environment");
        goto end;
    }
    construct_provider(&provider, "dio_manager", NULL, PROVIDER_JSON_TOKEN_HINT,
                       PROVIDER_LOAD_STRATEGY_DEFAULT);
    /* Namespace names the configuration; it does not contact its process.
     * Library preserves FILE/DIR/STRATEGY environment overrides and JSON/BCF. */
    root = (void *)(uintptr_t)provider.words[PROVIDER_ROOT_WORD];
    identification = child(child(root, "iap2"), "accessoryIdentification");
    if (!string_value(identification, "displayName", values->name, sizeof(values->name)) ||
        !string_value(identification, "manufacturer", values->manufacturer,
                      sizeof(values->manufacturer)) ||
        !string_value(identification, "firmwareVersion", values->firmware,
                      sizeof(values->firmware))) {
        destroy_provider(&provider);
        fail("config_values");
        goto end;
    }
    destroy_provider(&provider);
    fd = open(P5092_SERIAL_PATH, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        fail("serial_open");
        goto end;
    }
    do {
        got = read(fd, serial, sizeof(serial));
    } while (got < 0 && errno == EINTR);
    close(fd);
    if (got <= 0) {
        fail("serial_read");
        goto end;
    }
    memset(&md5, 0, sizeof(md5));
    construct_md5(&md5);
    update_md5(&md5, serial, (unsigned)got);
    memset(serial, 0, sizeof(serial));
    digest = digest_md5(&md5);
    if (digest && digest->size == IAP2_ID_SERIAL_DIGEST_BYTES && digest->data) {
        for (i = 0; i < IAP2_ID_SERIAL_DIGEST_BYTES; ++i) {
            values->serial[i * 2u] = hex[digest->data[i] >> 4];
            values->serial[i * 2u + 1u] = hex[digest->data[i] & 15u];
        }
        okay = 1;
    } else
        fail("serial_digest");
    destroy_md5(&md5);
    goto end;
symbols:
    fail("util_symbols");
end:
    dlclose(lib);
    if (!okay)
        memset(values, 0, sizeof(*values));
    return okay;
}
