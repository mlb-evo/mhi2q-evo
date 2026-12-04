#include "iap2_identity.h"
#include "../../common/iap2/iap2_application_profile.h"
#include <string.h>
int cm_usb_message_received(unsigned id) {
    for (unsigned i = 0;
         i < sizeof(iap2_application_received) / sizeof(iap2_application_received[0]); ++i) {
        if (id == iap2_application_received[i]) {
            return 1;
        }
    }
    return 0;
}
static void put16(unsigned char *p, unsigned value) {
    p[0] = (unsigned char)(value >> 8);
    p[1] = (unsigned char)value;
}
static unsigned tlv(unsigned char *p, unsigned tag, const void *data, unsigned size) {
    unsigned total = IAP2_CONTROL_TLV_HEADER_BYTES + size;
    put16(p, total);
    put16(p + IAP2_CONTROL_TLV_TAG_OFFSET, tag);
    if (size)
        memcpy(p + IAP2_CONTROL_TLV_HEADER_BYTES, data, size);
    return total;
}
unsigned cm_usb_identity(const unsigned char *source, unsigned size, unsigned char *out,
                         unsigned capacity) {
    unsigned char profile[CM_USB_ID_PROFILE_BYTES] = {0}, group[CM_USB_ID_PROFILE_BYTES] = {0};
    unsigned char id[sizeof(uint16_t)], current[sizeof(uint16_t)];
    unsigned char power = CM_USB_ID_POWER_SOURCE, child3 = CM_USB_ID_STOCK_CHILD3_VALUE;
    unsigned at = IAP2_CONTROL_CSM_HEADER_BYTES, g = 0;
    const char name[] = "USBHostTransport";
    put16(id, CM_USB_ID_TRANSPORT);
    put16(current, CM_USB_ID_CURRENT_MA);
    unsigned char
        sent[sizeof(iap2_application_sent) / sizeof(iap2_application_sent[0]) * sizeof(uint16_t)];
    unsigned char received[sizeof(iap2_application_received) /
                           sizeof(iap2_application_received[0]) * sizeof(uint16_t)];
    for (unsigned i = 0; i < sizeof(iap2_application_sent) / sizeof(iap2_application_sent[0]);
         ++i) {
        put16(sent + i * sizeof(uint16_t), iap2_application_sent[i]);
    }
    for (unsigned i = 0;
         i < sizeof(iap2_application_received) / sizeof(iap2_application_received[0]); ++i) {
        put16(received + i * sizeof(uint16_t), iap2_application_received[i]);
    }
    at += tlv(profile + at, IAP2_ID_MESSAGES_SENT, sent, sizeof(sent));
    at += tlv(profile + at, IAP2_ID_MESSAGES_RECEIVED, received, sizeof(received));
    at += tlv(profile + at, IAP2_ID_POWER_SOURCE, &power, sizeof(power));
    at += tlv(profile + at, IAP2_ID_MAX_CURRENT, current, sizeof(current));
    g += tlv(group + g, CM_USB_ID_TRANSPORT_ID, id, sizeof(id));
    g += tlv(group + g, CM_USB_ID_NAME, name, sizeof(name));
    g += tlv(group + g, CM_USB_ID_SUPPORTS_IAP2, NULL, 0);
    g += tlv(group + g, CM_USB_ID_STOCK_CHILD3, &child3, sizeof(child3));
    g += tlv(group + g, CM_USB_ID_SUPPORTS_CARPLAY, NULL, 0);
    at += tlv(profile + at, IAP2_ID_USB_HOST, group, g);
    unsigned components =
        (unsigned)iap2_identity_application_components(profile + at, sizeof(profile) - at);
    if (!components) {
        return 0;
    }
    at += components;
    memcpy(profile, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES);
    put16(profile + IAP2_CONTROL_CSM_LENGTH_OFFSET, at);
    put16(profile + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET, IAP2_MSG_IDENTIFICATION_INFORMATION);
    return (unsigned)iap2_identity_merge(source, size, profile, at, out, capacity);
}
