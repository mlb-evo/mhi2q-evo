#ifndef SI_NATIVE_RECORDS_H
#define SI_NATIVE_RECORDS_H
#include "p5092_identity.h"
#include <pthread.h>
#include <stdint.h>

enum {
    SI_NATIVE_STRING_BYTES = 0x28,
    SI_NATIVE_PAYLOAD_BYTES = 0xc8,
    SI_NATIVE_RECORD_BYTES = 0xd0
};
/* Own storage uses the stock constructor/copy/destructor, never memcpy of live
 * UnicodeString8 mutexes or allocations. The opaque strings are not char*. */
struct si_native_payload {
    uint64_t detection_id;
    uint16_t vendor, product;
    unsigned char device, upstream_port, upstream_device, tier;
    uint16_t device_class, device_subclass;
    uint32_t connection, method;
    unsigned char name[SI_NATIVE_STRING_BYTES], serial[SI_NATIVE_STRING_BYTES],
        address[SI_NATIVE_STRING_BYTES], app_address[SI_NATIVE_STRING_BYTES];
    int32_t usb_stack_index;
    uint32_t test_state;
    unsigned char reset_triggered, padding[3];
};
struct si_native_record {
    uint32_t id, reserved;
    struct si_native_payload payload;
};
struct si_record_api {
    struct si_native_record *(*find)(void *proxy, uint32_t id);
    void (*add)(void *proxy, uint32_t id, const struct si_native_payload *payload);
    void (*copy_payload)(struct si_native_payload *destination,
                         const struct si_native_payload *source);
    void (*remove)(void *proxy, uint32_t id);
};
struct si_record_store {
    pthread_t event_thread;
    void *proxy;
    struct si_record_api api;
};
enum si_record_result { SI_RECORD_FAILED = 0, SI_RECORD_APPLIED = 1, SI_RECORD_USB_RETAINED = 2 };
/* Bind only from the verified SI drain event, with native ABI functions.
 * Callers resolve canonical persisted ID separately and initialize strings
 * through the native constructor before passing a payload. */
int si_records_init(struct si_record_store *store, void *proxy, const struct si_record_api *api);
int si_records_upsert(struct si_record_store *store, uint32_t id,
                      const struct si_native_payload *payload, unsigned usb_owned);
/* Wireless cleanup removes only a WLAN row when caller's generation owns it.
 * The caller checks epoch/generation/address; no row pointer is retained. */
int si_records_withdraw(struct si_record_store *store, uint32_t id, unsigned usb_owned);
#endif
