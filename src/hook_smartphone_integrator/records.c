#include "records.h"
#include <stddef.h>
#include <string.h>

typedef char
    payload_size_must_match[sizeof(struct si_native_payload) == SI_NATIVE_PAYLOAD_BYTES ? 1 : -1];
typedef char
    record_size_must_match[sizeof(struct si_native_record) == SI_NATIVE_RECORD_BYTES ? 1 : -1];
typedef char connection_offset_must_match
    [offsetof(struct si_native_payload, connection) == SI_PAYLOAD_CONNECTION_OFFSET ? 1 : -1];
typedef char method_offset_must_match
    [offsetof(struct si_native_payload, method) == SI_PAYLOAD_METHOD_OFFSET ? 1 : -1];

int si_records_init(struct si_record_store *s, void *proxy, const struct si_record_api *api) {
    if (!s || !proxy || !api || !api->find || !api->add || !api->copy_payload || !api->remove)
        return 0;
    memset(s, 0, sizeof(*s));
    s->event_thread = pthread_self();
    s->proxy = proxy;
    s->api = *api;
    return 1;
}
int si_records_upsert(struct si_record_store *s, uint32_t id,
                      const struct si_native_payload *payload, unsigned usb_owned) {
    struct si_native_record *row;
    if (!s || !s->proxy || !payload || usb_owned > 1 ||
        !pthread_equal(s->event_thread, pthread_self()))
        return SI_RECORD_FAILED;
    if (usb_owned)
        return SI_RECORD_USB_RETAINED;
    row = s->api.find(s->proxy, id);
    if (row) {
        if (row->id != id)
            return SI_RECORD_FAILED;
        s->api.copy_payload(&row->payload, payload);
    } else {
        s->api.add(s->proxy, id, payload);
        row = s->api.find(s->proxy, id);
        if (!row || row->id != id)
            return SI_RECORD_FAILED;
    }
    return SI_RECORD_APPLIED;
}
int si_records_withdraw(struct si_record_store *s, uint32_t id, unsigned usb_owned) {
    struct si_native_record *row;
    if (!s || !s->proxy || usb_owned > 1 || !pthread_equal(s->event_thread, pthread_self()))
        return SI_RECORD_FAILED;
    if (usb_owned)
        return SI_RECORD_USB_RETAINED;
    row = s->api.find(s->proxy, id);
    if (!row)
        return SI_RECORD_APPLIED;
    if (row->payload.connection != SI_NATIVE_CONNECTION_WLAN)
        return SI_RECORD_USB_RETAINED;
    s->api.remove(s->proxy, id);
    return s->api.find(s->proxy, id) ? SI_RECORD_FAILED : SI_RECORD_APPLIED;
}
