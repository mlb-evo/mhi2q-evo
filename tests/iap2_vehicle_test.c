#include "../src/common/iap2/iap2_vehicle.h"
#include "../src/common/iap2/iap2_identity.h"
#include <assert.h>
#include <string.h>

static void requests(void) {
    /* Literal bytes independent of the encoder's tags and lengths. */
    static const unsigned char status[] = {0, 4, 0, 3, 0, 4, 0, 4, 0, 4, 0, 6};
    static const unsigned char location[] = {0, 4, 0, 1, 0, 4, 0, 2, 0, 4, 0, 4};
    static const unsigned char unknown[] = {0, 5, 0x70, 0x12, 0xaa, 0, 4, 0, 3};
    static const unsigned char duplicate[] = {0, 4, 0, 3, 0, 4, 0, 3};
    static const unsigned char value_flag[] = {0, 5, 0, 3, 1};
    static const unsigned char short_tlv[] = {0, 3, 0, 3};
    unsigned mask = 99;
    assert(iap2_vehicle_parse_request(0xa100, status, sizeof(status), &mask) && mask == 7);
    assert(iap2_vehicle_parse_request(0xfffa, location, sizeof(location), &mask) && mask == 7);
    assert(iap2_vehicle_parse_request(0xa100, unknown, sizeof(unknown), &mask) && mask == 1);
    assert(!iap2_vehicle_parse_request(0xa100, duplicate, sizeof(duplicate), &mask) && !mask);
    assert(!iap2_vehicle_parse_request(0xa100, value_flag, sizeof(value_flag), &mask) && !mask);
    assert(!iap2_vehicle_parse_request(0xa100, short_tlv, sizeof(short_tlv), &mask) && !mask);
    for (size_t n = 1; n < sizeof(status); ++n) {
        if (n % 4) {
            assert(!iap2_vehicle_parse_request(0xa100, status, n, &mask) && !mask);
        }
    }
    assert(iap2_vehicle_parse_request(0xfffa, NULL, 0, &mask) && !mask);
    assert(!iap2_vehicle_parse_request(0xfffa, NULL, 1, &mask) && !mask);
    assert(!iap2_vehicle_parse_request(0xa101, status, sizeof(status), &mask) && !mask);
    unsigned char many[4 * 33];
    for (size_t n = 0; n < sizeof(many); n += 4) {
        memcpy(many + n, "\0\4\x70\x12", 4);
    }
    assert(!iap2_vehicle_parse_request(0xfffa, many, sizeof(many), &mask) && !mask);
}
static void status_vectors(void) {
    struct iap2_vehicle_status s = {7, 412, -6, 1};
    static const unsigned char expected[] = {0x40, 0x40, 0, 23, 0xa1, 1,    0, 6, 0, 3, 1, 0x9c,
                                             0,    6,    0, 4,  0xff, 0xff, 0, 5, 0, 6, 1};
    unsigned char out[128];
    size_t n = iap2_vehicle_encode_status(&s, 7, out, sizeof(out));
    assert(n == sizeof(expected) && !memcmp(out, expected, n));
    for (size_t cap = 0; cap < sizeof(expected); ++cap) {
        assert(!iap2_vehicle_encode_status(&s, 7, out, cap));
    }
    s.valid = 2;
    s.temperature_deci_c = -4;
    static const unsigned char zero_c[] = {0x40, 0x40, 0, 12, 0xa1, 1, 0, 6, 0, 4, 0, 0};
    assert(iap2_vehicle_encode_status(&s, 7, out, sizeof(out)) == sizeof(zero_c));
    assert(!memcmp(out, zero_c, sizeof(zero_c)));
    s.temperature_deci_c = 215;
    assert(iap2_vehicle_encode_status(&s, 2, out, sizeof(out)) == 12 && out[11] == 22);
    assert(!iap2_vehicle_encode_status(&s, 1, out, sizeof(out)));
    s.valid = 4;
    s.range_warning = 2;
    assert(!iap2_vehicle_encode_status(&s, 4, out, sizeof(out)));
}
static void pascd_vectors(void) {
    struct iap2_vehicle_speed_sample samples[50];
    char sentence[2048];
    for (unsigned i = 0; i < 50; ++i) {
        samples[i].monotonic_ms = 1000001 + i * 100;
        samples[i].speed_mm_s = 123 + i * 1000;
        samples[i].gear = IAP2_VEHICLE_GEAR_DRIVE;
    }
    static const char expected[] =
        "$PASCD,1000.001,C,D,0,10,0.00,0.123,0.10,1.123,0.20,2.123,0.30,3.123,0.40,"
        "4.123,0.50,5.123,0.60,6.123,0.70,7.123,0.80,8.123,0.90,9.123*41";
    assert(iap2_vehicle_format_pascd(samples, 10, sentence, sizeof(sentence)) == strlen(expected));
    assert(!strcmp(sentence, expected));
    samples[3].gear = IAP2_VEHICLE_GEAR_REVERSE;
    size_t n = iap2_vehicle_format_pascd(samples, 10, sentence, sizeof(sentence));
    assert(n && !strcmp(sentence + n - 3, "*57") && strstr(sentence, ",C,R,0,10,"));
    samples[0].monotonic_ms = 86401500;
    samples[0].gear = IAP2_VEHICLE_GEAR_UNKNOWN;
    assert(iap2_vehicle_format_pascd(samples, 1, sentence, sizeof(sentence)));
    assert(!strcmp(sentence, "$PASCD,1.500,C,U,0,1,0.00,0.123*64"));
    assert(!iap2_vehicle_format_pascd(samples, 10, sentence, sizeof(sentence)) && !sentence[0]);
    samples[0].monotonic_ms = 1;
    assert(iap2_vehicle_format_pascd(samples, 50, sentence, sizeof(sentence)));
    assert(!iap2_vehicle_format_pascd(samples, 51, sentence, sizeof(sentence)));
    assert(!iap2_vehicle_format_pascd(samples, 1, sentence, 10) && !sentence[0]);
    samples[0].gear = (enum iap2_vehicle_gear)99;
    assert(!iap2_vehicle_format_pascd(samples, 1, sentence, sizeof(sentence)));
}
static void nmea_vectors(void) {
    /* Standard public NMEA examples, not captured vehicle coordinates. */
    static const char gga[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
    static const char rmc[] =
        "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A";
    assert(iap2_vehicle_nmea_type(gga, strlen(gga)) == 1);
    assert(iap2_vehicle_nmea_type(rmc, strlen(rmc)) == 2);
    assert(!iap2_vehicle_nmea_type(rmc, strlen(rmc) - 1));
    char bad[sizeof(gga)];
    memcpy(bad, gga, sizeof(gga));
    bad[8] ^= 1;
    assert(!iap2_vehicle_nmea_type(bad, strlen(bad)));
    memcpy(bad, gga, sizeof(gga));
    bad[8] = 0;
    assert(!iap2_vehicle_nmea_type(bad, sizeof(bad) - 1));
    unsigned char out[256];
    size_t n = iap2_vehicle_encode_nmea(gga, strlen(gga), out, sizeof(out));
    static const unsigned char header[] = {0x40, 0x40, 0, 76, 0xff, 0xfb, 0, 70, 0, 0};
    assert(n == sizeof(header) + sizeof(gga));
    assert(!memcmp(out, header, sizeof(header)));
    assert(!memcmp(out + sizeof(header), gga, sizeof(gga)));
    assert(!iap2_vehicle_encode_nmea(gga, strlen(gga), out, n - 1));
}
static void identity_vectors(void) {
    static const unsigned char expected[] = {
        0,   36,  0,   20,  0,   6,   0,   0,   0x0f, 0x20, 0,   12,  0,    1,    'V', 'e',
        'h', 'i', 'c', 'l', 'e', 0,   0,   5,   0,    2,    1,   0,   9,    0,    6,   'A',
        'u', 'd', 'i', 0,   0,   40,  0,   21,  0,    6,    0,   0,   0x0f, 0x21, 0,   18,
        0,   1,   'V', 'e', 'h', 'i', 'c', 'l', 'e',  'S',  't', 'a', 't',  'u',  's', 0,
        0,   4,   0,   3,   0,   4,   0,   4,   0,    4,    0,   6};
    unsigned char out[192];
    size_t n = iap2_identity_vehicle_components(1, 7, out, sizeof(out));
    assert(n == sizeof(expected) && !memcmp(out, expected, n));
    for (size_t capacity = 0; capacity < sizeof(expected); ++capacity) {
        assert(!iap2_identity_vehicle_components(1, 7, out, capacity));
    }
    assert(!iap2_identity_vehicle_components(4, 7, out, sizeof(out)));
    assert(!iap2_identity_vehicle_components(1, 0, out, sizeof(out)));
    assert(!iap2_identity_vehicle_components(1, 8, out, sizeof(out)));
    n = iap2_identity_vehicle_components(1, 3, out, sizeof(out));
    assert(n == sizeof(expected) - 4 && out[37] == 36);
    assert(!memcmp(out + n - 8, "\0\4\0\3\0\4\0\4", 8));
    const unsigned char base[] = {0x40, 0x40, 0, 14, 0x1d, 1, 0, 4, 0, 6, 0, 4, 0, 7};
    n = iap2_identity_add_vehicle(base, sizeof(base), 1, 7, out, sizeof(out));
    const unsigned char registry[] = {0x40, 0x40, 0, 96, 0x1d, 1, 0,    6, 0,    6,
                                      0xa1, 1,    0, 8,  0,    7, 0xa1, 0, 0xa1, 2};
    assert(n == sizeof(registry) + sizeof(expected));
    assert(!memcmp(out, registry, sizeof(registry)));
    assert(!memcmp(out + sizeof(registry), expected, sizeof(expected)));
    unsigned status = 99, location = 99;
    assert(iap2_vehicle_identity_masks(out, n, &status, &location) && status == 7 && !location);
    out[19] = 3; /* Missing Stop declaration cannot advertise a usable subscription. */
    assert(iap2_vehicle_identity_masks(out, n, &status, &location) && !status && !location);
    out[19] = 2;
    unsigned char again[192];
    assert(
        !iap2_identity_add_vehicle(out, n, 1, 7, again, sizeof(again))); /* Duplicate components. */
    assert(!iap2_identity_add_vehicle(base, sizeof(base), 4, 7, out, sizeof(out)));
}
int main(void) {
    requests();
    status_vectors();
    pascd_vectors();
    nmea_vectors();
    identity_vectors();
    return 0;
}
