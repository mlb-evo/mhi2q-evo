#include "../../common/iap2/iap2_vehicle.h"
#include "../../common/iap2/iap2_identity.h"
#include <stdio.h>
#include <string.h>

static unsigned read16(const unsigned char *p) {
    return (unsigned)p[0] << 8 | p[1];
}
static void write16(unsigned char *p, unsigned value) {
    p[0] = (unsigned char)(value >> 8);
    p[1] = (unsigned char)value;
}
int iap2_vehicle_parse_request(unsigned message, const unsigned char *p, size_t n, unsigned *mask) {
    unsigned result = 0, fields = 0;
    if (!mask) {
        return 0;
    }
    *mask = 0;
    if ((!p && n) || (message != IAP2_MSG_START_VEHICLE_STATUS_UPDATES &&
                      message != IAP2_MSG_START_LOCATION_INFORMATION)) {
        return 0;
    }
    while (n) {
        if (n < IAP2_CONTROL_TLV_HEADER_BYTES || ++fields > IAP2_VEHICLE_REQUEST_MAX_FIELDS) {
            return 0;
        }
        unsigned length = read16(p), tag = read16(p + IAP2_CONTROL_TLV_TAG_OFFSET), bit = 0;
        if (length < IAP2_CONTROL_TLV_HEADER_BYTES || length > n) {
            return 0;
        }
        if (message == IAP2_MSG_START_VEHICLE_STATUS_UPDATES) {
            if (tag == IAP2_VEHICLE_REQUEST_RANGE) {
                bit = IAP2_VEHICLE_RANGE;
            } else if (tag == IAP2_VEHICLE_REQUEST_TEMPERATURE) {
                bit = IAP2_VEHICLE_TEMPERATURE;
            } else if (tag == IAP2_VEHICLE_REQUEST_RANGE_WARNING) {
                bit = IAP2_VEHICLE_RANGE_WARNING;
            }
        } else {
            if (tag == IAP2_LOCATION_REQUEST_GPGGA) {
                bit = IAP2_LOCATION_GPGGA;
            } else if (tag == IAP2_LOCATION_REQUEST_GPRMC) {
                bit = IAP2_LOCATION_GPRMC;
            } else if (tag == IAP2_LOCATION_REQUEST_SPEED) {
                bit = IAP2_LOCATION_SPEED;
            }
        }
        if (bit && (length != IAP2_CONTROL_TLV_HEADER_BYTES || (result & bit))) {
            return 0;
        }
        result |= bit;
        p += length;
        n -= length;
    }
    *mask = result;
    return 1;
}
static size_t begin(unsigned id, unsigned char *out, size_t capacity, size_t bytes) {
    if (!out || bytes > capacity || bytes > UINT16_MAX) {
        return 0;
    }
    memcpy(out, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES);
    write16(out + IAP2_CONTROL_CSM_LENGTH_OFFSET, (unsigned)bytes);
    write16(out + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET, id);
    return IAP2_CONTROL_CSM_HEADER_BYTES;
}
static size_t parameter(unsigned char *p, unsigned tag, unsigned value, unsigned bytes) {
    write16(p, IAP2_CONTROL_TLV_HEADER_BYTES + bytes);
    write16(p + IAP2_CONTROL_TLV_TAG_OFFSET, tag);
    if (bytes == sizeof(uint16_t)) {
        write16(p + IAP2_CONTROL_TLV_HEADER_BYTES, value);
    } else {
        p[IAP2_CONTROL_TLV_HEADER_BYTES] = (unsigned char)value;
    }
    return IAP2_CONTROL_TLV_HEADER_BYTES + bytes;
}
size_t iap2_vehicle_encode_status(const struct iap2_vehicle_status *s, unsigned want,
                                  unsigned char *out, size_t capacity) {
    if (!s || (want & ~IAP2_VEHICLE_ALL) || (s->valid & ~IAP2_VEHICLE_ALL) ||
        ((s->valid & IAP2_VEHICLE_RANGE_WARNING) && s->range_warning > IAP2_CONTROL_TRUE)) {
        return 0;
    }
    unsigned fields = want & s->valid;
    size_t bytes = IAP2_CONTROL_CSM_HEADER_BYTES;
    if (fields & IAP2_VEHICLE_RANGE) {
        bytes += IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint16_t);
    }
    if (fields & IAP2_VEHICLE_TEMPERATURE) {
        bytes += IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(int16_t);
    }
    if (fields & IAP2_VEHICLE_RANGE_WARNING) {
        bytes += IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint8_t);
    }
    size_t at = fields ? begin(IAP2_MSG_VEHICLE_STATUS_UPDATE, out, capacity, bytes) : 0;
    if (!at) {
        return 0;
    }
    if (fields & IAP2_VEHICLE_RANGE) {
        at += parameter(out + at, IAP2_VEHICLE_DATA_RANGE, s->range_km, sizeof(uint16_t));
    }
    if (fields & IAP2_VEHICLE_TEMPERATURE) {
        int dc = s->temperature_deci_c;
        int c = dc >= 0 ? (dc + 5) / 10 : -((5 - dc) / 10);
        at += parameter(out + at, IAP2_VEHICLE_DATA_TEMPERATURE, (uint16_t)c, sizeof(int16_t));
    }
    if (fields & IAP2_VEHICLE_RANGE_WARNING) {
        at +=
            parameter(out + at, IAP2_VEHICLE_DATA_RANGE_WARNING, s->range_warning, sizeof(uint8_t));
    }
    return at;
}
static int hex_digit(unsigned char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}
unsigned iap2_vehicle_nmea_type(const char *p, size_t n) {
    if (!p || n > IAP2_VEHICLE_NMEA_MAX_BYTES) {
        return 0;
    }
    if (n >= 2 && p[n - 2] == '\r' && p[n - 1] == '\n') {
        n -= 2;
    }
    if (n < 10 || p[0] != '$' || p[n - 3] != '*') {
        return 0;
    }
    unsigned type;
    if (!memcmp(p, "$GPGGA,", 7)) {
        type = IAP2_LOCATION_GPGGA;
    } else if (!memcmp(p, "$GPRMC,", 7)) {
        type = IAP2_LOCATION_GPRMC;
    } else {
        return 0;
    }
    unsigned checksum = 0;
    for (size_t i = 1; i < n - 3; ++i) {
        unsigned char c = (unsigned char)p[i];
        if (c < ' ' || c > '~' || c == '*' || c == '$') {
            return 0;
        }
        checksum ^= c;
    }
    int high = hex_digit((unsigned char)p[n - 2]), low = hex_digit((unsigned char)p[n - 1]);
    return high >= 0 && low >= 0 && checksum == (unsigned)(high * 16 + low) ? type : 0;
}
/* PASCD is generated exclusively by the owned speed codec. */
static size_t encode_sentence(const char *p, size_t n, unsigned char *out, size_t capacity) {
    size_t bytes = IAP2_CONTROL_CSM_HEADER_BYTES + IAP2_CONTROL_TLV_HEADER_BYTES + n + 1;
    size_t at = begin(IAP2_MSG_LOCATION_INFORMATION, out, capacity, bytes);
    if (!at) {
        return 0;
    }
    write16(out + at, (unsigned)(IAP2_CONTROL_TLV_HEADER_BYTES + n + 1));
    write16(out + at + IAP2_CONTROL_TLV_TAG_OFFSET, IAP2_LOCATION_DATA_SENTENCE);
    memcpy(out + at + IAP2_CONTROL_TLV_HEADER_BYTES, p, n);
    out[bytes - 1] = 0;
    return bytes;
}
size_t iap2_vehicle_encode_nmea(const char *p, size_t n, unsigned char *out, size_t capacity) {
    return iap2_vehicle_nmea_type(p, n) ? encode_sentence(p, n, out, capacity) : 0;
}
size_t iap2_vehicle_format_pascd(const struct iap2_vehicle_speed_sample *s, size_t count, char *out,
                                 size_t capacity) {
    if (!out || !capacity) {
        return 0;
    }
    out[0] = 0;
    if (!s || !count || count > IAP2_PASCD_PROTOCOL_MAX_SAMPLES) {
        return 0;
    }
    char gear = 'U';
    static const char states[] = {'U', 'D', 'R', 'N', 'P'};
    int reverse = 0;
    for (size_t i = 0; i < count; ++i) {
        if ((unsigned)s[i].gear >= sizeof(states) ||
            (i && s[i].monotonic_ms < s[i - 1].monotonic_ms)) {
            return 0;
        }
        reverse |= s[i].gear == IAP2_VEHICLE_GEAR_REVERSE;
    }
    gear = reverse ? 'R' : states[s[count - 1].gear];
    uint64_t ref = s[0].monotonic_ms % IAP2_PASCD_MILLISECONDS_PER_DAY;
    int n = snprintf(out, capacity, "$PASCD,%lu.%03u,C,%c,0,%u",
                     (unsigned long)(ref / IAP2_PASCD_MILLISECONDS_PER_SECOND),
                     (unsigned)(ref % IAP2_PASCD_MILLISECONDS_PER_SECOND), gear, (unsigned)count);
    if (n < 0 || (size_t)n >= capacity) {
        goto fail;
    }
    size_t at = (size_t)n;
    for (size_t i = 0; i < count; ++i) {
        uint64_t delta = s[i].monotonic_ms - s[0].monotonic_ms;
        if (delta >= IAP2_PASCD_MILLISECONDS_PER_DAY) {
            goto fail;
        }
        unsigned long cs = (unsigned long)((delta + IAP2_PASCD_MILLISECONDS_PER_CENTISECOND / 2) /
                                           IAP2_PASCD_MILLISECONDS_PER_CENTISECOND);
        n = snprintf(out + at, capacity - at, ",%lu.%02lu,%lu.%03lu",
                     cs / IAP2_PASCD_CENTISECONDS_PER_SECOND,
                     cs % IAP2_PASCD_CENTISECONDS_PER_SECOND,
                     (unsigned long)(s[i].speed_mm_s / IAP2_PASCD_MILLIMETERS_PER_METER),
                     (unsigned long)(s[i].speed_mm_s % IAP2_PASCD_MILLIMETERS_PER_METER));
        if (n < 0 || (size_t)n >= capacity - at) {
            goto fail;
        }
        at += (size_t)n;
    }
    unsigned char checksum = 0;
    for (size_t i = 1; i < at; ++i) {
        checksum ^= (unsigned char)out[i];
    }
    n = snprintf(out + at, capacity - at, "*%02X", checksum);
    if (n < 0 || (size_t)n >= capacity - at) {
        goto fail;
    }
    return at + (size_t)n;
fail:
    out[0] = 0;
    return 0;
}
size_t iap2_vehicle_encode_speed(const struct iap2_vehicle_speed_sample *samples, size_t count,
                                 unsigned char *out, size_t capacity) {
    /* Each uint32 speed needs at most 11 decimal characters including dot;
     * time offsets fit one day (8 characters including dot). */
    char sentence[64 + IAP2_PASCD_PROTOCOL_MAX_SAMPLES * 24];
    size_t n = iap2_vehicle_format_pascd(samples, count, sentence, sizeof(sentence));
    return n ? encode_sentence(sentence, n, out, capacity) : 0;
}
int iap2_vehicle_identity_masks(const unsigned char *p, size_t n, unsigned *status,
                                unsigned *location) {
    /* Parser bookkeeping only; these bits are never encoded on the wire. */
    enum {
        SENT_STATUS = 1u << 0,
        RECEIVED_START = 1u << 1,
        RECEIVED_STOP = 1u << 2,
        ALL_MESSAGES = SENT_STATUS | RECEIVED_START | RECEIVED_STOP,
        SEEN_LOCATION = 1u << 0,
        SEEN_STATUS = 1u << 1,
        SEEN_INFORMATION = 1u << 2
    };
    unsigned requested_status = 0, requested_location = 0, messages = 0, components = 0;
    unsigned engine_valid = 0;
    if (!status || !location) {
        return 0;
    }
    *status = *location = 0;
    if (!p || n < IAP2_CONTROL_CSM_HEADER_BYTES ||
        memcmp(p, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES) ||
        read16(p + IAP2_CONTROL_CSM_LENGTH_OFFSET) != n ||
        read16(p + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET) != IAP2_MSG_IDENTIFICATION_INFORMATION) {
        return 0;
    }
    p += IAP2_CONTROL_CSM_HEADER_BYTES;
    n -= IAP2_CONTROL_CSM_HEADER_BYTES;
    while (n) {
        if (n < IAP2_CONTROL_TLV_HEADER_BYTES) {
            return 0;
        }
        unsigned length = read16(p), tag = read16(p + IAP2_CONTROL_TLV_TAG_OFFSET);
        if (length < IAP2_CONTROL_TLV_HEADER_BYTES || length > n) {
            return 0;
        }
        const unsigned char *value = p + IAP2_CONTROL_TLV_HEADER_BYTES;
        size_t bytes = length - IAP2_CONTROL_TLV_HEADER_BYTES;
        if (tag == IAP2_ID_MESSAGES_SENT || tag == IAP2_ID_MESSAGES_RECEIVED) {
            if (bytes % sizeof(uint16_t)) {
                return 0;
            }
            for (size_t at = 0; at < bytes; at += sizeof(uint16_t)) {
                unsigned id = read16(value + at);
                if (tag == IAP2_ID_MESSAGES_SENT && id == IAP2_MSG_VEHICLE_STATUS_UPDATE) {
                    messages |= SENT_STATUS;
                }
                if (tag == IAP2_ID_MESSAGES_RECEIVED &&
                    id == IAP2_MSG_START_VEHICLE_STATUS_UPDATES) {
                    messages |= RECEIVED_START;
                }
                if (tag == IAP2_ID_MESSAGES_RECEIVED &&
                    id == IAP2_MSG_STOP_VEHICLE_STATUS_UPDATES) {
                    messages |= RECEIVED_STOP;
                }
            }
        } else if (tag == IAP2_ID_LOCATION_COMPONENT || tag == IAP2_ID_VEHICLE_STATUS_COMPONENT ||
                   tag == IAP2_ID_VEHICLE_INFORMATION_COMPONENT) {
            unsigned component_bit = tag == IAP2_ID_LOCATION_COMPONENT         ? SEEN_LOCATION
                                     : tag == IAP2_ID_VEHICLE_STATUS_COMPONENT ? SEEN_STATUS
                                                                               : SEEN_INFORMATION;
            if (components & component_bit) {
                return 0;
            }
            components |= component_bit;
            while (bytes) {
                if (bytes < IAP2_CONTROL_TLV_HEADER_BYTES) {
                    return 0;
                }
                unsigned size = read16(value), field = read16(value + IAP2_CONTROL_TLV_TAG_OFFSET);
                if (size < IAP2_CONTROL_TLV_HEADER_BYTES || size > bytes) {
                    return 0;
                }
                if (tag == IAP2_ID_VEHICLE_INFORMATION_COMPONENT &&
                    field == IAP2_VEHICLE_INFORMATION_ID_ENGINE) {
                    if (engine_valid || size != IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint8_t) ||
                        value[IAP2_CONTROL_TLV_HEADER_BYTES] > IAP2_VEHICLE_ENGINE_CNG) {
                        return 0;
                    }
                    engine_valid = 1;
                }
                unsigned bit = 0;
                if (tag == IAP2_ID_LOCATION_COMPONENT) {
                    if (field == IAP2_LOCATION_ID_GPGGA) {
                        bit = IAP2_LOCATION_GPGGA;
                    }
                    if (field == IAP2_LOCATION_ID_GPRMC) {
                        bit = IAP2_LOCATION_GPRMC;
                    }
                    if (field == IAP2_LOCATION_ID_VEHICLE_SPEED) {
                        bit = IAP2_LOCATION_SPEED;
                    }
                } else if (tag == IAP2_ID_VEHICLE_STATUS_COMPONENT) {
                    if (field == IAP2_VEHICLE_STATUS_ID_RANGE) {
                        bit = IAP2_VEHICLE_RANGE;
                    }
                    if (field == IAP2_VEHICLE_STATUS_ID_TEMPERATURE) {
                        bit = IAP2_VEHICLE_TEMPERATURE;
                    }
                    if (field == IAP2_VEHICLE_STATUS_ID_RANGE_WARNING) {
                        bit = IAP2_VEHICLE_RANGE_WARNING;
                    }
                }
                unsigned *mask =
                    tag == IAP2_ID_LOCATION_COMPONENT ? &requested_location : &requested_status;
                if (bit && (size != IAP2_CONTROL_TLV_HEADER_BYTES || (*mask & bit))) {
                    return 0;
                }
                *mask |= bit;
                value += size;
                bytes -= size;
            }
        }
        p += length;
        n -= length;
    }
    *status = engine_valid && messages == ALL_MESSAGES ? requested_status : 0;
    *location = requested_location;
    return 1;
}
