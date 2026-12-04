#ifndef IAP2_CONTROL_CODEC_H
#define IAP2_CONTROL_CODEC_H
#include <stddef.h>
#include <stdint.h>

/* Serialization only. No socket, receiver-readiness or authorization claim.
 * Adapter must establish Identify/MFi, a real receiver and current epoch,
 * then recheck them immediately before sending. Never log output credentials.
 * Inputs must remain alive and immutable during the call; output cannot alias.
 * Text fields are UTF-8 byte strings; identity semantics belong to receiver.
 */
/* Wireless CSM values used by the reference control codec. Keep the Python
 * control prototype in sync; tests compare independently encoded wire frames. */
enum iap2_control_message {
    IAP2_CONTROL_WIFI_REQUEST = 0x5702,
    IAP2_CONTROL_WIFI_RESPONSE = 0x5703,
    IAP2_CONTROL_CARPLAY_AVAILABILITY = 0x4300,
    IAP2_CONTROL_CARPLAY_START = 0x4301,
    IAP2_CONTROL_WIRELESS_AVAILABILITY = 0x4e0d,
    IAP2_CONTROL_TRANSPORT_NOTIFICATION = 0x4e0e
};
enum iap2_control_transport_field {
    IAP2_CONTROL_TRANSPORT_BLUETOOTH = 0,
    IAP2_CONTROL_TRANSPORT_USB = 1
};
enum iap2_control_availability_field { IAP2_CONTROL_AVAILABILITY_WIRELESS_GROUP = 1 };
enum iap2_control_wireless_availability_field { IAP2_CONTROL_WIRELESS_AVAILABLE = 0 };
enum iap2_control_carplay_availability_field {
    IAP2_CONTROL_CARPLAY_AVAILABLE = 0,
    IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER = 1
};
enum iap2_control_boolean { IAP2_CONTROL_FALSE = 0, IAP2_CONTROL_TRUE = 1 };
/* Defensive parser/storage bounds; not claimed protocol-wide maxima. */
#define IAP2_CONTROL_PARSE_FIELDS 16u
#define IAP2_CONTROL_STRING_MAX_BYTES 256u
enum iap2_control_wifi_field {
    IAP2_CONTROL_WIFI_SSID = 1,
    IAP2_CONTROL_WIFI_PASSPHRASE = 2,
    IAP2_CONTROL_WIFI_SECURITY = 3,
    IAP2_CONTROL_WIFI_CHANNEL = 4
};
enum iap2_control_start_field {
    IAP2_CONTROL_START_WIRELESS = 1,
    IAP2_CONTROL_START_PORT = 2,
    IAP2_CONTROL_START_DEVICE_ID = 3,
    IAP2_CONTROL_START_PUBLIC_KEY = 4,
    IAP2_CONTROL_START_SOURCE_VERSION = 5
};
enum iap2_control_wireless_field {
    IAP2_CONTROL_WIRELESS_SSID = 0,
    IAP2_CONTROL_WIRELESS_PASSPHRASE = 1,
    IAP2_CONTROL_WIRELESS_CHANNEL = 2,
    IAP2_CONTROL_WIRELESS_ADDRESS = 3,
    IAP2_CONTROL_WIRELESS_SECURITY = 4
};
#define IAP2_CONTROL_SECURITY_WPA_WPA2 2
#define IAP2_CONTROL_CSM_HEADER_BYTES 6u
#define IAP2_CONTROL_CSM_MARKER "@@"
#define IAP2_CONTROL_CSM_MARKER_BYTES 2u
#define IAP2_CONTROL_CSM_LENGTH_OFFSET 2u
#define IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET 4u
#define IAP2_CONTROL_TLV_HEADER_BYTES 4u
#define IAP2_CONTROL_TLV_TAG_OFFSET 2u
#define IAP2_CONTROL_SSID_MAX_BYTES 32u
#define IAP2_CONTROL_PASSPHRASE_MIN_BYTES 8u
#define IAP2_CONTROL_PASSPHRASE_MAX_BYTES 63u

#define IAP2_CONTROL_MAX_ADDRESSES 4
#define IAP2_CONTROL_MAX_FRAME 1024
struct iap2_control_text {
    const unsigned char *data;
    size_t size;
}; /* excludes NUL */
struct iap2_control_endpoint {
    struct iap2_control_text ssid, passphrase, device_id, public_key, source_version;
    struct iap2_control_text addresses[IAP2_CONTROL_MAX_ADDRESSES];
    unsigned address_count, channel, port;
};
/* Returns complete CSM size, or zero (output buffer cleared) on invalid input.
 * WPA/WPA2 only. Port is uint32 on the wire. IPs must be numeric unicast.
 */
size_t iap2_control_encode(unsigned message, const struct iap2_control_endpoint *endpoint,
                           unsigned char *output, size_t capacity);
/* Decode a complete local 0x5703 configuration. Text views borrow input bytes.
 * Only Wi-Fi fields are updated; leave receiver identity/address fields intact. */
int iap2_control_decode_wifi(const unsigned char *, size_t, struct iap2_control_endpoint *);
#endif
