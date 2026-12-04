#include "wireless_payload.h"
#include <string.h>

int si_wireless_payload_make(const struct si_p5092_support *api, struct si_native_payload *payload,
                             const struct si_wireless_identity *identity) {
    if (!api || !api->string_construct || !api->strings.set || !api->strings.destroy || !payload ||
        !identity || !identity->serial_size || identity->serial_size > CP_BT_SERIAL_MAX_BYTES ||
        identity->name_size > CP_BT_NAME_MAX_BYTES ||
        memchr(identity->serial, 0, identity->serial_size) ||
        memchr(identity->name, 0, identity->name_size)) {
        return 0;
    }
    memset(payload, 0, sizeof(*payload));
    payload->connection = SI_NATIVE_CONNECTION_WLAN;
    payload->method = SI_NATIVE_METHOD_CARPLAY;
    payload->usb_stack_index = -1;
    api->string_construct(payload->name);
    api->string_construct(payload->serial);
    api->string_construct(payload->address);
    api->string_construct(payload->app_address);
    api->strings.set(payload->serial, (const char *)identity->serial,
                     SI_NATIVE_WIRELESS_BYTES_ENCODING, identity->serial_size,
                     SI_NATIVE_WIRELESS_BYTES_COPY);
    if (identity->name_size) {
        api->strings.set(payload->name, identity->name, SI_NATIVE_WIRELESS_BYTES_ENCODING,
                         identity->name_size, SI_NATIVE_WIRELESS_BYTES_COPY);
    }
    return 1;
}
void si_wireless_payload_destroy(const struct si_p5092_support *api,
                                 struct si_native_payload *payload) {
    api->strings.destroy(payload->app_address);
    api->strings.destroy(payload->address);
    api->strings.destroy(payload->serial);
    api->strings.destroy(payload->name);
}
