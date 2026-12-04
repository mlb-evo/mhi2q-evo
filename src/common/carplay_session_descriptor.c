#include "carplay_session_descriptor.h"
#include <string.h>

static void put(unsigned char *at, uint64_t value, unsigned size) {
    while (size) {
        at[--size] = (unsigned char)value;
        value >>= 8;
    }
}
static uint64_t get(const unsigned char *at, unsigned size) {
    uint64_t value = 0;
    while (size--)
        value = (value << 8) | *at++;
    return value;
}
int cp_session_descriptor_valid(const struct cp_session_descriptor *d) {
    return d && d->pid && d->pid <= INT32_MAX && d->device && d->device != UINT32_MAX &&
           d->launch && d->revision && d->epoch && d->generation &&
           (d->connector == CP_SESSION_CONNECTOR_OLD || d->connector == CP_SESSION_CONNECTOR_NEW) &&
           ((d->transport == CP_SESSION_USB && d->usb_slot != CP_SESSION_NO_USB_SLOT) ||
            (d->transport == CP_SESSION_WLAN && d->usb_slot == CP_SESSION_NO_USB_SLOT));
}
int cp_session_descriptor_same(const struct cp_session_descriptor *a,
                               const struct cp_session_descriptor *b) {
    return a && b && a->transport == b->transport && a->pid == b->pid && a->device == b->device &&
           a->connector == b->connector && a->usb_slot == b->usb_slot && a->launch == b->launch &&
           a->revision == b->revision && a->epoch == b->epoch && a->generation == b->generation;
}
size_t cp_session_descriptor_encode(const struct cp_session_descriptor *d, unsigned char *out,
                                    size_t capacity) {
    if (!out || capacity < CP_SESSION_WIRE_BYTES || !cp_session_descriptor_valid(d))
        return 0;
    memset(out, 0, CP_SESSION_WIRE_BYTES);
    memcpy(out, CP_SESSION_MAGIC, CP_SESSION_MAGIC_BYTES);
    out[CP_SESSION_VERSION_OFFSET] = CP_SESSION_VERSION;
    out[CP_SESSION_TRANSPORT_OFFSET] = d->transport;
    put(out + CP_SESSION_PID_OFFSET, d->pid, CP_SESSION_SCALAR_BYTES);
    put(out + CP_SESSION_DEVICE_OFFSET, d->device, CP_SESSION_SCALAR_BYTES);
    put(out + CP_SESSION_CONNECTOR_OFFSET, d->connector, CP_SESSION_SCALAR_BYTES);
    put(out + CP_SESSION_USB_SLOT_OFFSET, d->usb_slot, CP_SESSION_SCALAR_BYTES);
    put(out + CP_SESSION_LAUNCH_OFFSET, d->launch, CP_SESSION_IDENTITY_BYTES);
    put(out + CP_SESSION_REVISION_OFFSET, d->revision, CP_SESSION_IDENTITY_BYTES);
    put(out + CP_SESSION_EPOCH_OFFSET, d->epoch, CP_SESSION_IDENTITY_BYTES);
    put(out + CP_SESSION_GENERATION_OFFSET, d->generation, CP_SESSION_IDENTITY_BYTES);
    return CP_SESSION_WIRE_BYTES;
}
int cp_session_descriptor_decode(const unsigned char *data, size_t size,
                                 struct cp_session_descriptor *out) {
    struct cp_session_descriptor d;
    if (!data || !out || size != CP_SESSION_WIRE_BYTES ||
        memcmp(data, CP_SESSION_MAGIC, CP_SESSION_MAGIC_BYTES) ||
        data[CP_SESSION_VERSION_OFFSET] != CP_SESSION_VERSION)
        return 0;
    for (unsigned i = 0; i < CP_SESSION_RESERVED_BYTES; ++i)
        if (data[CP_SESSION_RESERVED_OFFSET + i])
            return 0;
    d.transport = (enum cp_session_transport)data[CP_SESSION_TRANSPORT_OFFSET];
    d.pid = get(data + CP_SESSION_PID_OFFSET, CP_SESSION_SCALAR_BYTES);
    d.device = get(data + CP_SESSION_DEVICE_OFFSET, CP_SESSION_SCALAR_BYTES);
    d.connector = get(data + CP_SESSION_CONNECTOR_OFFSET, CP_SESSION_SCALAR_BYTES);
    d.usb_slot = get(data + CP_SESSION_USB_SLOT_OFFSET, CP_SESSION_SCALAR_BYTES);
    d.launch = get(data + CP_SESSION_LAUNCH_OFFSET, CP_SESSION_IDENTITY_BYTES);
    d.revision = get(data + CP_SESSION_REVISION_OFFSET, CP_SESSION_IDENTITY_BYTES);
    d.epoch = get(data + CP_SESSION_EPOCH_OFFSET, CP_SESSION_IDENTITY_BYTES);
    d.generation = get(data + CP_SESSION_GENERATION_OFFSET, CP_SESSION_IDENTITY_BYTES);
    if (!cp_session_descriptor_valid(&d))
        return 0;
    *out = d;
    return 1;
}
