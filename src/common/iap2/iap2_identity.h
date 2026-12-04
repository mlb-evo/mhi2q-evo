#ifndef IAP2_IDENTITY_H
#define IAP2_IDENTITY_H
#include <stddef.h>
#include <stdint.h>
#include "iap2_messages.h"
#include "iap2_control_codec.h"

enum iap2_identity_field {
    IAP2_ID_NAME = 0,
    IAP2_ID_MODEL = 1,
    IAP2_ID_MANUFACTURER = 2,
    IAP2_ID_SERIAL = 3,
    IAP2_ID_FIRMWARE = 4,
    IAP2_ID_HARDWARE = 5,
    IAP2_ID_MESSAGES_SENT = 6,
    IAP2_ID_MESSAGES_RECEIVED = 7,
    IAP2_ID_POWER_SOURCE = 8,
    IAP2_ID_MAX_CURRENT = 9,
    IAP2_ID_EA_PROTOCOL = 10,
    IAP2_ID_CURRENT_LANGUAGE = 12,
    IAP2_ID_SUPPORTED_LANGUAGE = 13,
    IAP2_ID_SERIAL_COMPONENT = 14,
    IAP2_ID_USB_DEVICE = 15,
    IAP2_ID_USB_HOST = 16,
    IAP2_ID_BLUETOOTH_COMPONENT = 17,
    IAP2_ID_VEHICLE_INFORMATION_COMPONENT = 20,
    IAP2_ID_VEHICLE_STATUS_COMPONENT = 21,
    IAP2_ID_LOCATION_COMPONENT = 22,
    IAP2_ID_WIRELESS_COMPONENT = 24
};
enum iap2_wireless_identity_field {
    IAP2_WIRELESS_ID_COMPONENT = 0,
    IAP2_WIRELESS_ID_NAME = 1,
    IAP2_WIRELESS_ID_SUPPORTED = 2,
    IAP2_WIRELESS_ID_TRANSPORT = 3,
    IAP2_WIRELESS_ID_TRANSPORT_NAME = 4,
    IAP2_WIRELESS_ID_CARPLAY = 5,
    IAP2_WIRELESS_ID_FIELD_COUNT = IAP2_WIRELESS_ID_CARPLAY + 1,
    IAP2_WIRELESS_COMPONENT = 2,
    IAP2_WIRELESS_TRANSPORT = 1
};
/* Reviewed wireless Identify extension; SSID comes from the current AP snapshot. */
size_t iap2_identity_wireless_component(const unsigned char *ssid, size_t ssid_size,
                                        unsigned char *output, size_t capacity);
enum iap2_ea_identity_field {
    IAP2_EA_ID_PROTOCOL = 0,
    IAP2_EA_ID_NAME = 1,
    IAP2_EA_ID_MATCH_ACTION = 2,
    IAP2_EA_MATCH_NONE = 0
};
enum iap2_location_identity_field {
    IAP2_LOCATION_ID_COMPONENT = 0,
    IAP2_LOCATION_ID_NAME = 1,
    IAP2_LOCATION_ID_GPGGA = 17,
    IAP2_LOCATION_ID_GPRMC = 18,
    IAP2_LOCATION_ID_VEHICLE_SPEED = 20,
    IAP2_LOCATION_COMPONENT = 1
};
enum iap2_vehicle_information_identity_field {
    IAP2_VEHICLE_INFORMATION_ID_COMPONENT = 0,
    IAP2_VEHICLE_INFORMATION_ID_NAME = 1,
    IAP2_VEHICLE_INFORMATION_ID_ENGINE = 2,
    IAP2_VEHICLE_INFORMATION_ID_DISPLAY_NAME = 6,
    IAP2_VEHICLE_INFORMATION_COMPONENT = 0x0f20
};
enum iap2_vehicle_status_identity_field {
    IAP2_VEHICLE_STATUS_ID_COMPONENT = 0,
    IAP2_VEHICLE_STATUS_ID_NAME = 1,
    IAP2_VEHICLE_STATUS_ID_RANGE = 3,
    IAP2_VEHICLE_STATUS_ID_TEMPERATURE = 4,
    IAP2_VEHICLE_STATUS_ID_RANGE_WARNING = 6,
    IAP2_VEHICLE_STATUS_COMPONENT = 0x0f21
};
/* Explicit verified engine type, never a default. Caller supplies only fields
 * backed by its admitted provider and must satisfy the native fuel-prompt
 * prerequisite before including RangeWarning. Does not alter the profile. */
size_t iap2_identity_vehicle_components(unsigned engine, unsigned fields, unsigned char *output,
                                        size_t capacity);
/* Rebuild our complete Identify with measured metadata and matching message
 * declarations. Input/output must not alias. No stock object is patched. */
size_t iap2_identity_add_vehicle(const unsigned char *, size_t, unsigned engine, unsigned fields,
                                 unsigned char *, size_t);
/* Complete common EA, location and route-guidance display TLVs; zero on
 * insufficient space. */
size_t iap2_identity_application_components(unsigned char *output, size_t capacity);
/* Internal provider buffer policy, not an asserted iAP2 protocol maximum. */
#define IAP2_ID_TEXT_MAX_BYTES 127u
#define IAP2_ID_SERIAL_DIGEST_BYTES 16u
#define IAP2_ID_SERIAL_HEX_BYTES (IAP2_ID_SERIAL_DIGEST_BYTES * 2u)
#define IAP2_ID_SOURCE_MAX_BYTES 1024u
struct iap2_identity_values {
    char name[IAP2_ID_TEXT_MAX_BYTES + 1u];
    char manufacturer[IAP2_ID_TEXT_MAX_BYTES + 1u];
    char firmware[IAP2_ID_TEXT_MAX_BYTES + 1u];
    char serial[IAP2_ID_SERIAL_HEX_BYTES + 1u];
};
/* P5092 profile constants are verified stock metadata, not captured unit data.
 * Encodes identity strings only; transport capabilities belong to the adapter.
 * Returns zero and clears output on invalid input or insufficient space. */
size_t iap2_identity_encode_p5092(const struct iap2_identity_values *values, unsigned char *output,
                                  size_t capacity);
/* Inputs must remain immutable and must not alias output.
 * Replace all source fields in a capabilities-only Identify template. Source
 * must have the P5092 field set and repeat count; saved identities are rejected. */
size_t iap2_identity_merge(const unsigned char *source, size_t source_size,
                           const unsigned char *profile, size_t profile_size, unsigned char *output,
                           size_t capacity);
#endif
