#include "iap2_identity.h"
#include "iap2_vehicle.h"
#include "iap2_application_profile.h"
#include "route_guidance.h"
#include "../utf8.h"
#include <string.h>

static unsigned read16(const unsigned char *p) {
    return ((unsigned)p[0] << 8) | p[1];
}
static void write16(unsigned char *p, unsigned n) {
    p[0] = (unsigned char)(n >> 8);
    p[1] = (unsigned char)n;
}
static size_t text_size(const char *p, size_t limit) {
    size_t n;
    for (n = 0; n <= limit; ++n)
        if (!p[n])
            return n;
    return 0;
}
static size_t append_text(unsigned char *out, size_t at, size_t cap, unsigned tag, const char *text,
                          size_t limit) {
    size_t n = text_size(text, limit);
    size_t size = IAP2_CONTROL_TLV_HEADER_BYTES + n + 1u;
    if (!n || at > cap || size > cap - at)
        return 0;
    write16(out + at, (unsigned)size);
    write16(out + at + 2, tag);
    memcpy(out + at + IAP2_CONTROL_TLV_HEADER_BYTES, text, n + 1u);
    return at + size;
}
static void header(unsigned char *out, size_t size) {
    out[0] = '@';
    out[1] = '@';
    write16(out + 2, (unsigned)size);
    write16(out + 4, IAP2_MSG_IDENTIFICATION_INFORMATION);
}
size_t iap2_identity_encode_p5092(const struct iap2_identity_values *v, unsigned char *out,
                                  size_t cap) {
    size_t at = IAP2_CONTROL_CSM_HEADER_BYTES, i;
    if (!out)
        return 0;
    memset(out, 0, cap);
    if (!v || cap < at ||
        text_size(v->serial, IAP2_ID_SERIAL_HEX_BYTES) != IAP2_ID_SERIAL_HEX_BYTES)
        return 0;
    for (i = 0; i < IAP2_ID_SERIAL_HEX_BYTES; ++i)
        if (!((v->serial[i] >= '0' && v->serial[i] <= '9') ||
              (v->serial[i] >= 'a' && v->serial[i] <= 'f')))
            return 0;
#define TEXT(tag, value, limit)                                                                    \
    do {                                                                                           \
        at = append_text(out, at, cap, tag, value, limit);                                         \
        if (!at)                                                                                   \
            goto invalid;                                                                          \
    } while (0)
    TEXT(IAP2_ID_NAME, v->name, IAP2_ID_TEXT_MAX_BYTES);
    TEXT(IAP2_ID_MODEL, "MIB2", sizeof("MIB2") - 1u);
    TEXT(IAP2_ID_MANUFACTURER, v->manufacturer, IAP2_ID_TEXT_MAX_BYTES);
    TEXT(IAP2_ID_SERIAL, v->serial, IAP2_ID_SERIAL_HEX_BYTES);
    TEXT(IAP2_ID_FIRMWARE, v->firmware, IAP2_ID_TEXT_MAX_BYTES);
    TEXT(IAP2_ID_HARDWARE, "1.0.0", sizeof("1.0.0") - 1u);
    TEXT(IAP2_ID_CURRENT_LANGUAGE, "en", sizeof("en") - 1u);
    TEXT(IAP2_ID_SUPPORTED_LANGUAGE, "en", sizeof("en") - 1u);
    TEXT(IAP2_ID_SUPPORTED_LANGUAGE, "de", sizeof("de") - 1u);
#undef TEXT
    header(out, at);
    return at;
invalid:
    memset(out, 0, cap);
    return 0;
}
static size_t component_tlv(unsigned char *out, unsigned tag, const void *data, size_t size) {
    write16(out, (unsigned)(IAP2_CONTROL_TLV_HEADER_BYTES + size));
    write16(out + IAP2_CONTROL_TLV_TAG_OFFSET, tag);
    if (size) {
        memcpy(out + IAP2_CONTROL_TLV_HEADER_BYTES, data, size);
    }
    return IAP2_CONTROL_TLV_HEADER_BYTES + size;
}
size_t iap2_identity_wireless_component(const unsigned char *ssid, size_t ssid_size,
                                        unsigned char *out, size_t cap) {
    unsigned char group[IAP2_CONTROL_SSID_MAX_BYTES + 1 +
                        IAP2_WIRELESS_ID_FIELD_COUNT * IAP2_CONTROL_TLV_HEADER_BYTES +
                        2 * sizeof(uint16_t)];
    unsigned char value[sizeof(uint16_t)], name[IAP2_CONTROL_SSID_MAX_BYTES + 1];
    size_t at = 0;
    if (!out || !ssid || !ssid_size || ssid_size > IAP2_CONTROL_SSID_MAX_BYTES ||
        !wcp_utf8_valid(ssid, ssid_size)) {
        return 0;
    }
    memcpy(name, ssid, ssid_size);
    name[ssid_size] = 0;
    write16(value, IAP2_WIRELESS_COMPONENT);
    at += component_tlv(group + at, IAP2_WIRELESS_ID_COMPONENT, value, sizeof(value));
    at += component_tlv(group + at, IAP2_WIRELESS_ID_NAME, name, ssid_size + 1);
    at += component_tlv(group + at, IAP2_WIRELESS_ID_SUPPORTED, NULL, 0);
    write16(value, IAP2_WIRELESS_TRANSPORT);
    at += component_tlv(group + at, IAP2_WIRELESS_ID_TRANSPORT, value, sizeof(value));
    at += component_tlv(group + at, IAP2_WIRELESS_ID_TRANSPORT_NAME, NULL, 0);
    at += component_tlv(group + at, IAP2_WIRELESS_ID_CARPLAY, NULL, 0);
    if (cap < IAP2_CONTROL_TLV_HEADER_BYTES + at) {
        return 0;
    }
    return component_tlv(out, IAP2_ID_WIRELESS_COMPONENT, group, at);
}
size_t iap2_identity_vehicle_components(unsigned engine, unsigned fields, unsigned char *out,
                                        size_t capacity) {
    unsigned char group[96], encoded[192], id[sizeof(uint16_t)];
    const char info_name[] = "Vehicle", status_name[] = "VehicleStatus", display[] = "Audi";
    if (!out || engine > IAP2_VEHICLE_ENGINE_CNG || !fields || (fields & ~IAP2_VEHICLE_ALL)) {
        return 0;
    }
    unsigned char value = (unsigned char)engine;
    write16(id, IAP2_VEHICLE_INFORMATION_COMPONENT);
    size_t g = component_tlv(group, IAP2_VEHICLE_INFORMATION_ID_COMPONENT, id, sizeof(id));
    g += component_tlv(group + g, IAP2_VEHICLE_INFORMATION_ID_NAME, info_name, sizeof(info_name));
    g += component_tlv(group + g, IAP2_VEHICLE_INFORMATION_ID_ENGINE, &value, sizeof(value));
    g += component_tlv(group + g, IAP2_VEHICLE_INFORMATION_ID_DISPLAY_NAME, display,
                       sizeof(display));
    size_t at = component_tlv(encoded, IAP2_ID_VEHICLE_INFORMATION_COMPONENT, group, g);
    write16(id, IAP2_VEHICLE_STATUS_COMPONENT);
    g = component_tlv(group, IAP2_VEHICLE_STATUS_ID_COMPONENT, id, sizeof(id));
    g += component_tlv(group + g, IAP2_VEHICLE_STATUS_ID_NAME, status_name, sizeof(status_name));
    if (fields & IAP2_VEHICLE_RANGE) {
        g += component_tlv(group + g, IAP2_VEHICLE_STATUS_ID_RANGE, NULL, 0);
    }
    if (fields & IAP2_VEHICLE_TEMPERATURE) {
        g += component_tlv(group + g, IAP2_VEHICLE_STATUS_ID_TEMPERATURE, NULL, 0);
    }
    if (fields & IAP2_VEHICLE_RANGE_WARNING) {
        g += component_tlv(group + g, IAP2_VEHICLE_STATUS_ID_RANGE_WARNING, NULL, 0);
    }
    at += component_tlv(encoded + at, IAP2_ID_VEHICLE_STATUS_COMPONENT, group, g);
    if (capacity < at) {
        return 0;
    }
    memcpy(out, encoded, at);
    return at;
}
size_t iap2_identity_application_components(unsigned char *out, size_t cap) {
    size_t at = 0, g, i;
    unsigned char group[IAP2_ID_TEXT_MAX_BYTES + 4u * IAP2_CONTROL_TLV_HEADER_BYTES];
    unsigned char match = IAP2_EA_MATCH_NONE;
    unsigned char component[sizeof(uint16_t)];
    if (!out) {
        return 0;
    }
    for (i = 0;
         i < sizeof(iap2_application_ea_protocols) / sizeof(iap2_application_ea_protocols[0]);
         ++i) {
        unsigned char protocol = (unsigned char)(i + 1u);
        const char *name = iap2_application_ea_protocols[i];
        g = component_tlv(group, IAP2_EA_ID_PROTOCOL, &protocol, sizeof(protocol));
        g += component_tlv(group + g, IAP2_EA_ID_NAME, name, strlen(name) + 1u);
        g += component_tlv(group + g, IAP2_EA_ID_MATCH_ACTION, &match, sizeof(match));
        if (at > cap || g + IAP2_CONTROL_TLV_HEADER_BYTES > cap - at) {
            return 0;
        }
        at += component_tlv(out + at, IAP2_ID_EA_PROTOCOL, group, g);
    }
    write16(component, IAP2_LOCATION_COMPONENT);
    g = component_tlv(group, IAP2_LOCATION_ID_COMPONENT, component, sizeof(component));
    g += component_tlv(group + g, IAP2_LOCATION_ID_NAME, IAP2_APPLICATION_LOCATION_NAME,
                       sizeof(IAP2_APPLICATION_LOCATION_NAME));
    g += component_tlv(group + g, IAP2_LOCATION_ID_GPGGA, NULL, 0);
    g += component_tlv(group + g, IAP2_LOCATION_ID_GPRMC, NULL, 0);
    g += component_tlv(group + g, IAP2_LOCATION_ID_VEHICLE_SPEED, NULL, 0);
    if (at > cap || g + IAP2_CONTROL_TLV_HEADER_BYTES > cap - at) {
        return 0;
    }
    at += component_tlv(out + at, IAP2_ID_LOCATION_COMPONENT, group, g);
    /* RouteGuidanceDisplayComponent, MHI3 field order; limits are policy. */
    static const unsigned rgd_limits[][2] = {
        {IAP2_RGD_COMPONENT_MAX_CURRENT_ROAD, IAP2_RGD_COMPONENT_TEXT_LIMIT_BYTES},
        {IAP2_RGD_COMPONENT_MAX_DESTINATION, IAP2_RGD_COMPONENT_TEXT_LIMIT_BYTES},
        {IAP2_RGD_COMPONENT_MAX_AFTER_MANEUVER_ROAD, IAP2_RGD_COMPONENT_TEXT_LIMIT_BYTES},
        {IAP2_RGD_COMPONENT_MAX_MANEUVER_DESCRIPTION, IAP2_RGD_COMPONENT_TEXT_LIMIT_BYTES},
        {IAP2_RGD_COMPONENT_MAX_MANEUVER_CAPACITY, IAP2_RGD_COMPONENT_STORAGE_CAPACITY},
        {IAP2_RGD_COMPONENT_MAX_LANE_DESCRIPTION, IAP2_RGD_COMPONENT_TEXT_LIMIT_BYTES},
        {IAP2_RGD_COMPONENT_MAX_LANE_CAPACITY, IAP2_RGD_COMPONENT_STORAGE_CAPACITY}};
    write16(component, IAP2_RGD_COMPONENT_IDENTIFIER);
    g = component_tlv(group, IAP2_RGD_COMPONENT_ID, component, sizeof(component));
    g += component_tlv(group + g, IAP2_RGD_COMPONENT_NAME, IAP2_RGD_COMPONENT_NAME_TEXT,
                       sizeof(IAP2_RGD_COMPONENT_NAME_TEXT));
    for (i = 0; i < sizeof(rgd_limits) / sizeof(rgd_limits[0]); ++i) {
        write16(component, rgd_limits[i][1]);
        g += component_tlv(group + g, rgd_limits[i][0], component, sizeof(component));
    }
    if (g + IAP2_CONTROL_TLV_HEADER_BYTES > cap - at) {
        return 0;
    }
    return at + component_tlv(out + at, IAP2_ID_ROUTE_GUIDANCE_COMPONENT, group, g);
}
static int source_tag(unsigned tag) {
    return tag <= IAP2_ID_HARDWARE || tag == IAP2_ID_CURRENT_LANGUAGE ||
           tag == IAP2_ID_SUPPORTED_LANGUAGE;
}
static int valid_frame(const unsigned char *p, size_t n) {
    return p && n >= IAP2_CONTROL_CSM_HEADER_BYTES && n <= UINT16_MAX && p[0] == '@' &&
           p[1] == '@' && read16(p + 2) == n &&
           read16(p + 4) == IAP2_MSG_IDENTIFICATION_INFORMATION;
}
size_t iap2_identity_add_vehicle(const unsigned char *source, size_t n, unsigned engine,
                                 unsigned fields, unsigned char *out, size_t capacity) {
    unsigned char components[192];
    size_t extra = iap2_identity_vehicle_components(engine, fields, components, sizeof(components));
    unsigned sent = 0, received = 0;
    if (!out || !extra || !valid_frame(source, n) || capacity < IAP2_CONTROL_CSM_HEADER_BYTES) {
        return 0;
    }
    size_t at = IAP2_CONTROL_CSM_HEADER_BYTES;
    for (size_t offset = IAP2_CONTROL_CSM_HEADER_BYTES; offset < n;) {
        if (n - offset < IAP2_CONTROL_TLV_HEADER_BYTES) {
            return 0;
        }
        unsigned length = read16(source + offset);
        unsigned tag = read16(source + offset + IAP2_CONTROL_TLV_TAG_OFFSET);
        if (length < IAP2_CONTROL_TLV_HEADER_BYTES || length > n - offset ||
            tag == IAP2_ID_VEHICLE_INFORMATION_COMPONENT ||
            tag == IAP2_ID_VEHICLE_STATUS_COMPONENT) {
            return 0;
        }
        unsigned ids[2], count = 0;
        if (tag == IAP2_ID_MESSAGES_SENT || tag == IAP2_ID_MESSAGES_RECEIVED) {
            if ((length - IAP2_CONTROL_TLV_HEADER_BYTES) % sizeof(uint16_t)) {
                return 0;
            }
            if (tag == IAP2_ID_MESSAGES_SENT) {
                if (sent++) {
                    return 0;
                }
                ids[count++] = IAP2_MSG_VEHICLE_STATUS_UPDATE;
            } else {
                if (received++) {
                    return 0;
                }
                ids[count++] = IAP2_MSG_START_VEHICLE_STATUS_UPDATES;
                ids[count++] = IAP2_MSG_STOP_VEHICLE_STATUS_UPDATES;
            }
        }
        unsigned missing[2], missing_count = 0;
        for (unsigned i = 0; i < count; ++i) {
            int present = 0;
            for (unsigned pos = IAP2_CONTROL_TLV_HEADER_BYTES; pos < length;
                 pos += sizeof(uint16_t)) {
                present |= read16(source + offset + pos) == ids[i];
            }
            if (!present) {
                missing[missing_count++] = ids[i];
            }
        }
        size_t bytes = length + missing_count * sizeof(uint16_t);
        if (bytes > capacity - at) {
            return 0;
        }
        memcpy(out + at, source + offset, length);
        write16(out + at, (unsigned)bytes);
        for (unsigned i = 0; i < missing_count; ++i) {
            write16(out + at + length + i * sizeof(uint16_t), missing[i]);
        }
        at += bytes;
        offset += length;
    }
    if (sent != 1 || received != 1 || extra > capacity - at || at + extra > UINT16_MAX) {
        return 0;
    }
    memcpy(out + at, components, extra);
    at += extra;
    header(out, at);
    return at;
}
size_t iap2_identity_merge(const unsigned char *source, size_t sn, const unsigned char *profile,
                           size_t pn, unsigned char *out, size_t cap) {
    unsigned counts[IAP2_ID_SUPPORTED_LANGUAGE + 1u] = {0};
    size_t at, n, size;
    unsigned tag;
    if (!out)
        return 0;
    memset(out, 0, cap);
    if (!valid_frame(source, sn) || !valid_frame(profile, pn) || sn > cap)
        return 0;
    for (at = IAP2_CONTROL_CSM_HEADER_BYTES; at < sn; at += size) {
        if (sn - at < IAP2_CONTROL_TLV_HEADER_BYTES)
            return 0;
        size = read16(source + at);
        tag = read16(source + at + 2);
        if (size <= IAP2_CONTROL_TLV_HEADER_BYTES + 1u || size > sn - at || !source_tag(tag) ||
            size > IAP2_CONTROL_TLV_HEADER_BYTES + IAP2_ID_TEXT_MAX_BYTES + 1u ||
            source[at + size - 1u] ||
            memchr(source + at + IAP2_CONTROL_TLV_HEADER_BYTES, 0,
                   size - IAP2_CONTROL_TLV_HEADER_BYTES - 1u))
            return 0;
        ++counts[tag];
    }
    for (tag = IAP2_ID_NAME; tag <= IAP2_ID_HARDWARE; ++tag)
        if (counts[tag] != 1)
            return 0;
    if (counts[IAP2_ID_CURRENT_LANGUAGE] != 1 || counts[IAP2_ID_SUPPORTED_LANGUAGE] != 2)
        return 0;
    /* Validate everything before copying: no partial frame on failure. */
    n = sn;
    for (at = IAP2_CONTROL_CSM_HEADER_BYTES; at < pn; at += size) {
        if (pn - at < IAP2_CONTROL_TLV_HEADER_BYTES)
            return 0;
        size = read16(profile + at);
        tag = read16(profile + at + 2);
        if (size < IAP2_CONTROL_TLV_HEADER_BYTES || size > pn - at || source_tag(tag) ||
            size > cap - n || size > UINT16_MAX - n)
            return 0;
        n += size;
    }
    memcpy(out, source, sn);
    memcpy(out + sn, profile + IAP2_CONTROL_CSM_HEADER_BYTES, pn - IAP2_CONTROL_CSM_HEADER_BYTES);
    header(out, n);
    return n;
}
