#include "p5092_records.h"
#include <dlfcn.h>
#include <stdint.h>
#include <string.h>

#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
#include "p5092_records_fingerprint.h"
enum {
    SI_CONTROLLER_SINGLETON_ADDRESS = 0x1c5910,
    SI_CONTROLLER_PROXY_OFFSET = 0x108,
    SI_PROXY_ROWS_COUNT_OFFSET = 0x1b8,
    SI_PROXY_ROWS_CAPACITY_OFFSET = 0x1bc,
    SI_PROXY_ROWS_POINTER_OFFSET = 0x1c0,
    SI_STOCK_ADD_RECORD_ADDRESS = 0x16ec80,
    SI_STOCK_COPY_PAYLOAD_ADDRESS = 0x1698c0,
    SI_STOCK_REMOVE_RECORD_ADDRESS = 0x169974
};
static uint32_t word(const void *base, size_t offset) {
    uint32_t value;
    memcpy(&value, (const unsigned char *)base + offset, sizeof(value));
    return value;
}
static struct si_native_record *find(void *proxy, uint32_t id) {
    uint32_t count = word(proxy, SI_PROXY_ROWS_COUNT_OFFSET);
    uint32_t capacity = word(proxy, SI_PROXY_ROWS_CAPACITY_OFFSET);
    struct si_native_record **rows =
        (struct si_native_record **)(uintptr_t)word(proxy, SI_PROXY_ROWS_POINTER_OFFSET);
    uint32_t i;
    if (count > capacity || (count && !rows))
        return NULL;
    for (i = 0; i < count; i++) {
        if (!rows[i])
            return NULL;
        if (rows[i]->id == id)
            return rows[i];
    }
    return NULL;
}
#endif
int si_p5092_records_prepare(struct si_record_api *prepared) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    void **singleton =
        dlsym(RTLD_DEFAULT, "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE");
    struct si_record_api api;
    size_t i;
    /* Reject other images before accessing any fixed instruction address. */
    if (!prepared || (uintptr_t)singleton != SI_CONTROLLER_SINGLETON_ADDRESS ||
        word((const void *)SI_STOCK_ADD_RECORD_ADDRESS, 0) != UINT32_C(0xe92d47f0) ||
        word((const void *)SI_STOCK_ADD_RECORD_ADDRESS, 4) != UINT32_C(0xe1a08001) ||
        word((const void *)SI_STOCK_COPY_PAYLOAD_ADDRESS, 0) != UINT32_C(0xe1d130b8) ||
        word((const void *)SI_STOCK_COPY_PAYLOAD_ADDRESS, 4) != UINT32_C(0xedd10b00) ||
        word((const void *)SI_STOCK_REMOVE_RECORD_ADDRESS, 0) != UINT32_C(0xe59021b8))
        return 0;
    for (i = 0; i < sizeof(si_records_code_checks) / sizeof(si_records_code_checks[0]); i++) {
        if (memcmp((const void *)si_records_code_checks[i].address, si_records_code_checks[i].bytes,
                   si_records_code_checks[i].size))
            return 0;
    }
    api.find = find;
    api.add =
        (void (*)(void *, uint32_t, const struct si_native_payload *))SI_STOCK_ADD_RECORD_ADDRESS;
    api.copy_payload = (void (*)(struct si_native_payload *,
                                 const struct si_native_payload *))SI_STOCK_COPY_PAYLOAD_ADDRESS;
    api.remove = (void (*)(void *, uint32_t))SI_STOCK_REMOVE_RECORD_ADDRESS;
    *prepared = api;
    return 1;
#else
    (void)prepared;
    return 0;
#endif
}

int si_p5092_records_bind_prepared(struct si_record_store *store,
                                   const struct si_record_api *prepared) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    void **singleton =
        dlsym(RTLD_DEFAULT, "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE");
    void *proxy;
    if (!prepared || (uintptr_t)singleton != SI_CONTROLLER_SINGLETON_ADDRESS || !*singleton)
        return 0;
    proxy = (unsigned char *)*singleton + SI_CONTROLLER_PROXY_OFFSET;
    if (word(proxy, SI_PROXY_ROWS_COUNT_OFFSET) > word(proxy, SI_PROXY_ROWS_CAPACITY_OFFSET))
        return 0;
    return si_records_init(store, proxy, prepared);
#else
    (void)store;
    (void)prepared;
    return 0;
#endif
}
int si_p5092_records_bind(struct si_record_store *store) {
    struct si_record_api api;
    return si_p5092_records_prepare(&api) && si_p5092_records_bind_prepared(store, &api);
}
