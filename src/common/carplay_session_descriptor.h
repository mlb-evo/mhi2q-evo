#ifndef CARPLAY_SESSION_DESCRIPTOR_H
#define CARPLAY_SESSION_DESCRIPTOR_H
#include <stddef.h>
#include <stdint.h>

/* Project-private SI -> manager descriptor, integers big endian. A connector
 * is a physical firmware parameter; transport is selected independently by SI.
 * This codec is not authentication: the IPC owner must match actual launched
 * PID/source and selected native device before admitting a descriptor. */
enum cp_session_transport { CP_SESSION_USB = 1, CP_SESSION_WLAN = 2 };
enum cp_session_connector { CP_SESSION_CONNECTOR_OLD = 1, CP_SESSION_CONNECTOR_NEW = 2 };
#define CP_SESSION_SOCKET_PATH "/tmp/carplay-manager-session.sock"
#define CP_SESSION_MAGIC "CSM1"
#define CP_SESSION_NO_USB_SLOT UINT32_MAX
enum {
    CP_SESSION_MAGIC_BYTES = 4,
    CP_SESSION_VERSION = 1,
    CP_SESSION_VERSION_OFFSET = CP_SESSION_MAGIC_BYTES,
    CP_SESSION_TRANSPORT_OFFSET = CP_SESSION_VERSION_OFFSET + 1,
    CP_SESSION_RESERVED_OFFSET = CP_SESSION_TRANSPORT_OFFSET + 1,
    CP_SESSION_RESERVED_BYTES = 2,
    CP_SESSION_SCALAR_BYTES = 4,
    CP_SESSION_IDENTITY_BYTES = 8,
    CP_SESSION_PID_OFFSET = CP_SESSION_RESERVED_OFFSET + CP_SESSION_RESERVED_BYTES,
    CP_SESSION_DEVICE_OFFSET = CP_SESSION_PID_OFFSET + CP_SESSION_SCALAR_BYTES,
    CP_SESSION_CONNECTOR_OFFSET = CP_SESSION_DEVICE_OFFSET + CP_SESSION_SCALAR_BYTES,
    CP_SESSION_USB_SLOT_OFFSET = CP_SESSION_CONNECTOR_OFFSET + CP_SESSION_SCALAR_BYTES,
    CP_SESSION_LAUNCH_OFFSET = CP_SESSION_USB_SLOT_OFFSET + CP_SESSION_SCALAR_BYTES,
    CP_SESSION_REVISION_OFFSET = CP_SESSION_LAUNCH_OFFSET + CP_SESSION_IDENTITY_BYTES,
    CP_SESSION_EPOCH_OFFSET = CP_SESSION_REVISION_OFFSET + CP_SESSION_IDENTITY_BYTES,
    CP_SESSION_GENERATION_OFFSET = CP_SESSION_EPOCH_OFFSET + CP_SESSION_IDENTITY_BYTES,
    CP_SESSION_WIRE_BYTES = CP_SESSION_GENERATION_OFFSET + CP_SESSION_IDENTITY_BYTES
};
struct cp_session_descriptor {
    enum cp_session_transport transport;
    uint32_t pid, device, connector, usb_slot;
    uint64_t launch, revision, epoch, generation;
};
int cp_session_descriptor_valid(const struct cp_session_descriptor *);
int cp_session_descriptor_same(const struct cp_session_descriptor *,
                               const struct cp_session_descriptor *);
size_t cp_session_descriptor_encode(const struct cp_session_descriptor *, unsigned char *, size_t);
/* Exact frame; trailing bytes and unknown/reserved fields are rejected.
 * A failed decode leaves output unchanged. Stream framing belongs to IPC. */
int cp_session_descriptor_decode(const unsigned char *, size_t, struct cp_session_descriptor *);
#endif
