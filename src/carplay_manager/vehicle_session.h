#ifndef CM_VEHICLE_SESSION_H
#define CM_VEHICLE_SESSION_H
#include "../common/iap2/iap2_vehicle.h"
#include "../common/carplay_nav.h"

/* Manager policy, milliseconds. PASCD protocol permits 1..50 sentences/s;
 * our one authoritative producer samples at 5 Hz and emits at 1 Hz. */
enum {
    CM_VEHICLE_STATUS_INTERVAL_MS = 1000,
    CM_VEHICLE_SAMPLE_INTERVAL_MS = 200,
    CM_VEHICLE_SPEED_FRESH_MS = 1000,
    CM_VEHICLE_NMEA_FRESH_MS = 2000,
    CM_VEHICLE_RETRY_INTERVAL_MS = 200,
    CM_VEHICLE_SPEED_SAMPLES = 10,
    /* Diagnostic cadence of the PASCD summary line (sent at 1 Hz). */
    CM_VEHICLE_LOG_INTERVAL_MS = 30000,
    CM_VEHICLE_STATUS_FRAME_BYTES = IAP2_CONTROL_CSM_HEADER_BYTES +
                                    2 * (IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint16_t)) +
                                    IAP2_CONTROL_TLV_HEADER_BYTES + sizeof(uint8_t)
};
struct cm_vehicle_nmea {
    char sentence[IAP2_VEHICLE_NMEA_MAX_BYTES + 1];
    size_t size;
    uint64_t observed_ms, revision;
};
/* Owned, mutex-copied provider view. Status stays valid until DSI invalidation
 * or loss of the corresponding proxy; speed uses its ORIGINAL acquisition time.
 * A ready provider with no valid measurements must publish invalid fields.
 * No borrowed native pointers or wall-clock GNSS time cross this boundary. */
struct cm_vehicle_measurements {
    uint64_t generation;
    struct iap2_vehicle_status status;
    unsigned speed_valid, standstill_valid, standstill, reverse_valid, reverse;
    uint32_t speed_mm_s;
    uint64_t speed_observed_ms;
    unsigned park_valid, parked;
    uint64_t park_observed_ms;
    struct cm_vehicle_nmea gga, rmc;
    struct cp_nav_fix fix;
};
struct cm_vehicle_session {
    uint64_t epoch, source_generation, now;
    unsigned status_requested, location_requested;
    unsigned status_supported, location_supported;
    unsigned status_sent, sample_count, speed_logged;
    uint64_t status_at, speed_at, sample_at, retry_at, gga_sent, rmc_sent, speed_log_at;
    unsigned char sent_status[CM_VEHICLE_STATUS_FRAME_BYTES];
    size_t sent_status_size;
    struct iap2_vehicle_speed_sample samples[CM_VEHICLE_SPEED_SAMPLES];
};
/* One event-loop owner. emit returns 1 only after copying/admitting the entire
 * CSM into the transport's bounded queue; 0 leaves newest work pending, -1
 * aborts the session. The transport owns failure after successful admission. */
typedef int (*cm_vehicle_emit)(void *, const unsigned char *, size_t);
void cm_vehicle_session_begin(struct cm_vehicle_session *, uint64_t epoch,
                              unsigned status_supported, unsigned location_supported, uint64_t now);
void cm_vehicle_session_reset(struct cm_vehicle_session *);
/* Returns 1 handled, 0 unknown, -1 malformed. A malformed replacement request
 * revokes that subscription instead of retaining an earlier broad request. */
int cm_vehicle_session_receive(struct cm_vehicle_session *, unsigned message, const unsigned char *,
                               size_t);
int cm_vehicle_session_tick(struct cm_vehicle_session *, uint64_t epoch,
                            const struct cm_vehicle_measurements *, uint64_t now, cm_vehicle_emit,
                            void *);
/* Observe sources while the transport queue is occupied, without attempting
 * admission or moving retry deadlines. The same event-loop owner calls tick
 * once mandatory control/artwork traffic has had its turn. */
int cm_vehicle_session_observe(struct cm_vehicle_session *, uint64_t epoch,
                               const struct cm_vehicle_measurements *, uint64_t now);
#endif
