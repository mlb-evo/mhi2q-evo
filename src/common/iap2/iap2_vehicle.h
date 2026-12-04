#ifndef IAP2_VEHICLE_H
#define IAP2_VEHICLE_H
#include "iap2_control_codec.h"
#include "iap2_messages.h"
#include <stdint.h>

/* MFi R29 97.18 and R32 41. These are three separate tag namespaces. */
enum iap2_vehicle_request_field {
    IAP2_VEHICLE_REQUEST_RANGE = 3,
    IAP2_VEHICLE_REQUEST_TEMPERATURE = 4,
    IAP2_VEHICLE_REQUEST_RANGE_WARNING = 6
};
enum iap2_vehicle_data_field {
    IAP2_VEHICLE_DATA_RANGE = 3,
    IAP2_VEHICLE_DATA_TEMPERATURE = 4,
    IAP2_VEHICLE_DATA_RANGE_WARNING = 6
};
enum iap2_location_request_field {
    IAP2_LOCATION_REQUEST_GPGGA = 1,
    IAP2_LOCATION_REQUEST_GPRMC = 2,
    IAP2_LOCATION_REQUEST_SPEED = 4
};
enum iap2_location_data_field { IAP2_LOCATION_DATA_SENTENCE = 0 };
enum iap2_vehicle_engine {
    IAP2_VEHICLE_ENGINE_GASOLINE = 0,
    IAP2_VEHICLE_ENGINE_DIESEL = 1,
    IAP2_VEHICLE_ENGINE_ELECTRIC = 2,
    IAP2_VEHICLE_ENGINE_CNG = 3
};
enum iap2_vehicle_field_mask {
    IAP2_VEHICLE_RANGE = 1u << 0,
    IAP2_VEHICLE_TEMPERATURE = 1u << 1,
    IAP2_VEHICLE_RANGE_WARNING = 1u << 2,
    IAP2_VEHICLE_ALL = IAP2_VEHICLE_RANGE | IAP2_VEHICLE_TEMPERATURE | IAP2_VEHICLE_RANGE_WARNING
};
enum iap2_location_field_mask {
    IAP2_LOCATION_GPGGA = 1u << 0,
    IAP2_LOCATION_GPRMC = 1u << 1,
    IAP2_LOCATION_SPEED = 1u << 2,
    IAP2_LOCATION_ALL = IAP2_LOCATION_GPGGA | IAP2_LOCATION_GPRMC | IAP2_LOCATION_SPEED
};
enum iap2_vehicle_gear {
    IAP2_VEHICLE_GEAR_UNKNOWN,
    IAP2_VEHICLE_GEAR_DRIVE,
    IAP2_VEHICLE_GEAR_REVERSE,
    IAP2_VEHICLE_GEAR_NEUTRAL,
    IAP2_VEHICLE_GEAR_PARK
};
enum {
    IAP2_PASCD_PROTOCOL_MAX_SAMPLES = 50,
    IAP2_PASCD_MILLISECONDS_PER_DAY = 86400000,
    IAP2_PASCD_MILLISECONDS_PER_SECOND = 1000,
    IAP2_PASCD_MILLISECONDS_PER_CENTISECOND = 10,
    IAP2_PASCD_CENTISECONDS_PER_SECOND = 100,
    IAP2_PASCD_MILLIMETERS_PER_METER = 1000
};
/* Defensive storage policy, not a protocol-wide NMEA limit. */
#define IAP2_VEHICLE_REQUEST_MAX_FIELDS 32u
#define IAP2_VEHICLE_NMEA_MAX_BYTES 160u
struct iap2_vehicle_status {
    unsigned valid;
    uint16_t range_km;
    int16_t temperature_deci_c;
    unsigned range_warning;
};
struct iap2_vehicle_speed_sample {
    uint64_t monotonic_ms;
    uint32_t speed_mm_s;
    enum iap2_vehicle_gear gear;
};
/* Fully validate before publishing a result. Unknown well-formed fields are
 * ignored; duplicate supported fields and nonempty flag fields are rejected.
 * Empty requests select no fields. No clock or subscription state here. */
int iap2_vehicle_parse_request(unsigned message, const unsigned char *, size_t, unsigned *mask);
/* Complete CSMs. Zero means invalid input, no valid requested fields, or no
 * space. The caller must establish authentication and Identification admission. */
size_t iap2_vehicle_encode_status(const struct iap2_vehicle_status *, unsigned requested,
                                  unsigned char *, size_t);
/* Validates checksum and sentence family; returns its location mask, or zero.
 * Input excludes NUL, may end in CRLF. No coordinates are logged. */
unsigned iap2_vehicle_nmea_type(const char *, size_t);
size_t iap2_vehicle_encode_nmea(const char *, size_t, unsigned char *, size_t);
/* NUL-terminated PASCD, excluding NUL in the return size. Samples must be
 * ordered by monotonic time; reference timestamp rolls at one day. */
size_t iap2_vehicle_format_pascd(const struct iap2_vehicle_speed_sample *, size_t, char *, size_t);
size_t iap2_vehicle_encode_speed(const struct iap2_vehicle_speed_sample *, size_t, unsigned char *,
                                 size_t);
/* Derive subscriptions from the actual encoded Identify. Status requires
 * matching A100/A101/A102 declarations. No runtime switches. */
int iap2_vehicle_identity_masks(const unsigned char *, size_t, unsigned *status,
                                unsigned *location);
#endif
