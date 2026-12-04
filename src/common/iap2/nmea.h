#ifndef CP_NMEA_H
#define CP_NMEA_H
/* Comma-field indices include the sentence name as field zero. GPRMC numeric
 * fields use ordinary unsigned decimal text, never exponent/locale notation. */
enum {
    CP_RMC_NAME,
    CP_RMC_UTC,
    CP_RMC_STATUS,
    CP_RMC_LATITUDE,
    CP_RMC_NS,
    CP_RMC_LONGITUDE,
    CP_RMC_EW,
    CP_RMC_SPEED_KNOTS,
    CP_RMC_COURSE,
    CP_RMC_DATE,
    CP_RMC_VARIATION,
    CP_RMC_VARIATION_EW,
    CP_RMC_MODE,
    CP_RMC_REQUIRED_FIELDS = CP_RMC_DATE + 1,
    CP_RMC_MAX_FIELDS = 16
};
enum { CP_NMEA_NAME_BYTES = 6, CP_NMEA_LAT_INTEGER_DIGITS = 4, CP_NMEA_LON_INTEGER_DIGITS = 5 };
enum {
    CP_NMEA_STATUS_ACTIVE = 'A',
    CP_RMC_MODE_AUTONOMOUS = 'A',
    CP_RMC_MODE_DIFFERENTIAL = 'D',
    CP_RMC_MODE_ESTIMATED = 'E'
};
enum {
    CP_NMEA_DEGREE_MINUTES = 100,
    CP_NMEA_MINUTES_PER_DEGREE = 60,
    CP_NMEA_CIRCLE_DEGREES = 360,
    CP_NMEA_METRES_PER_NAUTICAL_MILE = 1852,
    CP_NMEA_SECONDS_PER_HOUR = 3600
};
#endif
