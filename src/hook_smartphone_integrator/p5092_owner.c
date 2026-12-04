#include "p5092_owner.h"
#include <dlfcn.h>
#include <string.h>
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
#include "p5092_owner_fingerprint.h"
enum {
    SI_OWNER_SINGLETON_ADDRESS = 0x1c5910,
    SI_OWNER_CONTROLLER_PROXY_OFFSET = 0x108,
    SI_OWNER_CONTROLLER_INTEGRATION_OFFSET = 0x734,
    SI_OWNER_CONTROLLER_PUBLISHER_OFFSET = 0xcc4,
    SI_OWNER_CONTROLLER_STATE_OFFSET = 0x11d0,
    SI_OWNER_CONTROLLER_STATES_OFFSET = 0x11d8,
    SI_OWNER_STATE_INITIALIZED = 1,
    SI_OWNER_STATE_RUNNING = 2,
    SI_OWNER_STATE_PROXY_OFFSET = 0x60,
    SI_OWNER_INITIALIZED_VPTR = 0x1c17b8,
    SI_OWNER_RUNNING_VPTR = 0x1c1888,
    SI_OWNER_PUBLISHER_VPTR = 0x1c15d0,
    SI_OWNER_PUBLISHER_SECONDARY_VPTR = 0x1c15fc,
    SI_OWNER_SET_STATE_ADDRESS = 0x165668,
    SI_OWNER_PUBLISH_ADDRESS = 0x1831e0,
    SI_OWNER_PENDING_DUMP_PID_OFFSET = 0x20,
    SI_OWNER_DEFAULT_APP_INFO_OFFSET = 0x420,
    SI_OWNER_APP_INFO_COUNT_OFFSET = 0x4c8,
    SI_OWNER_APP_INFO_CAPACITY_OFFSET = 0x4cc,
    SI_OWNER_APP_INFO_ROWS_OFFSET = 0x4d0,
    SI_OWNER_APP_INFO_PAYLOAD_OFFSET = 8,
    SI_OWNER_APP_INFO_PROCESS_REF_OFFSET = 8,
    SI_OWNER_APP_INFO_PROCESS_OFFSET = 12,
    SI_OWNER_NATIVE_APP_LIMIT = 4
};
static uint32_t word(const void *object, size_t offset) {
    uint32_t value;
    memcpy(&value, (const unsigned char *)object + offset, sizeof(value));
    return value;
}
static void *pointer(const void *object, size_t offset) {
    return (void *)(uintptr_t)word(object, offset);
}
static int valid_states(const struct si_p5092_owner_context *context) {
    void *initialized =
        pointer(context->controller,
                SI_OWNER_CONTROLLER_STATES_OFFSET + SI_OWNER_STATE_INITIALIZED * sizeof(uint32_t));
    void *running = pointer(context->controller, SI_OWNER_CONTROLLER_STATES_OFFSET +
                                                     SI_OWNER_STATE_RUNNING * sizeof(uint32_t));
    void *proxy = (unsigned char *)context->controller + SI_OWNER_CONTROLLER_PROXY_OFFSET;
    return initialized && running && word(initialized, 0) == SI_OWNER_INITIALIZED_VPTR &&
           word(running, 0) == SI_OWNER_RUNNING_VPTR &&
           pointer(initialized, SI_OWNER_STATE_PROXY_OFFSET) == proxy &&
           pointer(running, SI_OWNER_STATE_PROXY_OFFSET) == proxy;
}
static int valid_prepare_states(const struct si_p5092_owner_context *context) {
    void *proxy = (unsigned char *)context->controller + SI_OWNER_CONTROLLER_PROXY_OFFSET;
    void *initialized =
        pointer(context->controller,
                SI_OWNER_CONTROLLER_STATES_OFFSET + SI_OWNER_STATE_INITIALIZED * sizeof(uint32_t));
    void *running = pointer(context->controller, SI_OWNER_CONTROLLER_STATES_OFFSET +
                                                     SI_OWNER_STATE_RUNNING * sizeof(uint32_t));
    return initialized && word(initialized, 0) == SI_OWNER_INITIALIZED_VPTR &&
           pointer(initialized, SI_OWNER_STATE_PROXY_OFFSET) == proxy &&
           (!running || (word(running, 0) == SI_OWNER_RUNNING_VPTR &&
                         pointer(running, SI_OWNER_STATE_PROXY_OFFSET) == proxy));
}
static int processes_quiescent(const struct si_p5092_owner_context *context) {
    const void *proxy = (unsigned char *)context->controller + SI_OWNER_CONTROLLER_PROXY_OFFSET;
    const void *info = (const unsigned char *)proxy + SI_OWNER_DEFAULT_APP_INFO_OFFSET;
    const void *rows = pointer(proxy, SI_OWNER_APP_INFO_ROWS_OFFSET);
    uint32_t count = word(proxy, SI_OWNER_APP_INFO_COUNT_OFFSET), i;
    if (word(proxy, SI_OWNER_PENDING_DUMP_PID_OFFSET) ||
        word(proxy, SI_OWNER_PENDING_DUMP_PID_OFFSET + sizeof(uint32_t)) ||
        count > SI_OWNER_NATIVE_APP_LIMIT ||
        count > word(proxy, SI_OWNER_APP_INFO_CAPACITY_OFFSET) || (count && !rows))
        return 0;
    for (i = 0; i < count; i++) {
        const void *row = pointer(rows, i * sizeof(uint32_t));
        if (!row)
            return 0;
        if (word(row, 0) == SI_OWNER_APP_CARPLAY)
            info = (const unsigned char *)row + SI_OWNER_APP_INFO_PAYLOAD_OFFSET;
    }
    /* freeProcess(0x16a5f0) owns these UUID/ref/process fields. Do not suppress
     * an outstanding cleanup or borrow a still-live USB process for wireless. */
    return !word(info, 0) && !word(info, sizeof(uint32_t)) &&
           !word(info, SI_OWNER_APP_INFO_PROCESS_REF_OFFSET) &&
           !word(info, SI_OWNER_APP_INFO_PROCESS_OFFSET);
}
#endif
int si_p5092_owner_ready(const struct si_p5092_owner_context *context) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    void *proxy;
    uint32_t state;
    if (!context || !context->controller)
        return 0;
    proxy = (unsigned char *)context->controller + SI_OWNER_CONTROLLER_PROXY_OFFSET;
    state = word(context->controller, SI_OWNER_CONTROLLER_STATE_OFFSET);
    return (state == SI_OWNER_STATE_INITIALIZED || state == SI_OWNER_STATE_RUNNING) &&
           valid_prepare_states(context) &&
           (state != SI_OWNER_STATE_RUNNING || valid_states(context)) &&
           processes_quiescent(context) &&
           pointer(context->controller, SI_OWNER_CONTROLLER_INTEGRATION_OFFSET) &&
           word(proxy, SI_OWNER_APP_OFFSET) == SI_OWNER_APP_NONE &&
           word(proxy, SI_OWNER_CORE_STATE_OFFSET) == SI_OWNER_CORE_UNKNOWN &&
           word(proxy, SI_OWNER_USB_INDEX_OFFSET) == SI_OWNER_USB_NONE &&
           !((unsigned char *)proxy)[SI_OWNER_SERVICE_STARTED_OFFSET];
#else
    (void)context;
    return 0;
#endif
}
int si_p5092_owner_prepare(struct si_p5092_owner_api *prepared) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    struct si_p5092_owner_api candidate;
    void *singleton;
    size_t i;
    if (!prepared)
        return 0;
    singleton =
        dlsym(RTLD_DEFAULT, "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE");
    if ((uintptr_t)singleton != SI_OWNER_SINGLETON_ADDRESS)
        return 0;
    for (i = 0; i < sizeof(si_owner_checks) / sizeof(si_owner_checks[0]); i++) {
        if (memcmp((const void *)si_owner_checks[i].address, si_owner_checks[i].bytes,
                   si_owner_checks[i].size))
            return 0;
    }
    if (!si_p5092_records_prepare(&candidate.records))
        return 0;
    candidate.set_state = (void (*)(void *, unsigned))SI_OWNER_SET_STATE_ADDRESS;
    candidate.publish = (void (*)(void *, uint32_t, unsigned, unsigned, unsigned,
                                  unsigned))SI_OWNER_PUBLISH_ADDRESS;
    *prepared = candidate;
    return 1;
#else
    (void)prepared;
    return 0;
#endif
}
int si_p5092_owner_context_bind(struct si_p5092_owner_context *context,
                                const struct si_p5092_owner_api *prepared) {
#if defined(__QNXNTO__) && UINTPTR_MAX == UINT32_MAX
    void **singleton;
    void *publisher;
    if (!context || !prepared || !prepared->records.find || !prepared->set_state ||
        !prepared->publish) {
        return 0;
    }
    singleton =
        dlsym(RTLD_DEFAULT, "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE");
    if ((uintptr_t)singleton != SI_OWNER_SINGLETON_ADDRESS || !*singleton)
        return 0;
    publisher = pointer(*singleton, SI_OWNER_CONTROLLER_PUBLISHER_OFFSET);
    if (!publisher || word(publisher, 0) != SI_OWNER_PUBLISHER_VPTR ||
        word(publisher, sizeof(uint32_t)) != SI_OWNER_PUBLISHER_SECONDARY_VPTR)
        return 0;
    context->controller = *singleton;
    context->api = *prepared;
    return 1;
#else
    (void)context;
    (void)prepared;
    return 0;
#endif
}
