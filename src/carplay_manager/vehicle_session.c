#include "vehicle_session.h"
#include "../common/async_log.h"
#include <string.h>

void cm_vehicle_session_reset(struct cm_vehicle_session *s) {
    memset(s, 0, sizeof(*s));
}
void cm_vehicle_session_begin(struct cm_vehicle_session *s, uint64_t epoch, unsigned status,
                              unsigned location, uint64_t now) {
    cm_vehicle_session_reset(s);
    s->epoch = epoch;
    s->status_supported = status & IAP2_VEHICLE_ALL;
    s->location_supported = location & IAP2_LOCATION_ALL;
    s->now = now;
    cp_log_printf("vehicle_session=begin epoch=%llu status_supported=%u location_supported=%u\n",
                  (unsigned long long)epoch, s->status_supported, s->location_supported);
}
int cm_vehicle_session_receive(struct cm_vehicle_session *s, unsigned id, const unsigned char *p,
                               size_t n) {
    unsigned *requested;
    if (id == IAP2_MSG_START_VEHICLE_STATUS_UPDATES || id == IAP2_MSG_STOP_VEHICLE_STATUS_UPDATES) {
        requested = &s->status_requested;
        s->sent_status_size = 0;
    } else if (id == IAP2_MSG_START_LOCATION_INFORMATION ||
               id == IAP2_MSG_STOP_LOCATION_INFORMATION) {
        requested = &s->location_requested;
        s->sample_count = 0;
        s->sample_at = s->now;
        s->speed_at = s->now;
        s->gga_sent = s->rmc_sent = 0;
    } else {
        return 0;
    }
    *requested = 0;
    s->retry_at = 0;
    if (!s->epoch) {
        return -1;
    }
    unsigned mask = 0;
    int start =
        id == IAP2_MSG_START_VEHICLE_STATUS_UPDATES || id == IAP2_MSG_START_LOCATION_INFORMATION;
    int valid = start ? iap2_vehicle_parse_request(id, p, n, &mask) : n == 0;
    if (valid && start) {
        *requested = mask & (requested == &s->status_requested ? s->status_supported
                                                               : s->location_supported);
    }
    cp_log_printf(
        "vehicle_session=request epoch=%llu id=0x%04x valid=%d requested=%u supported=%u\n",
        (unsigned long long)s->epoch, id, valid, mask, *requested);
    return valid ? 1 : -1;
}
static int fresh(uint64_t now, uint64_t observed, uint64_t duration) {
    return now >= observed && now - observed <= duration;
}
static void source_reset(struct cm_vehicle_session *s, uint64_t generation) {
    s->source_generation = generation;
    /* Keep the rate budget across source reconnects. Another source becoming
     * ready must not trigger multiple status writes inside one second. */
    s->sent_status_size = 0;
    s->sample_count = 0;
    s->sample_at = s->speed_at = s->now;
    /* Provider sentence revisions are monotonic across individual proxy
     * replacements; do not replay GNSS because another source reconnected. */
    cp_log_printf("vehicle_session=source_reset epoch=%llu generation=%llu\n",
                  (unsigned long long)s->epoch, (unsigned long long)generation);
}
static void sample(struct cm_vehicle_session *s, const struct cm_vehicle_measurements *m) {
    int speed_live =
        m->speed_valid && fresh(s->now, m->speed_observed_ms, CM_VEHICLE_SPEED_FRESH_MS);
    int zero = !speed_live && m->standstill_valid && m->standstill;
    if (!speed_live && !zero) {
        s->sample_count = 0;
        return;
    }
    /* Never backfill samples after an event-loop gap or keep old samples when
     * backpressure misses a batch deadline. */
    unsigned expired = 0;
    while (expired < s->sample_count &&
           !fresh(s->now, s->samples[expired].monotonic_ms, CM_VEHICLE_SPEED_FRESH_MS)) {
        ++expired;
    }
    if (expired) {
        s->sample_count -= expired;
        memmove(s->samples, s->samples + expired, s->sample_count * sizeof(s->samples[0]));
    }
    if (s->now < s->sample_at) {
        return;
    }
    s->sample_at = s->now + CM_VEHICLE_SAMPLE_INTERVAL_MS;
    if (s->sample_count == CM_VEHICLE_SPEED_SAMPLES) {
        s->sample_count = 0;
    }
    struct iap2_vehicle_speed_sample *v = &s->samples[s->sample_count++];
    v->monotonic_ms = s->now;
    v->speed_mm_s = zero ? 0 : m->speed_mm_s;
    /* A reverse=false bit does not identify D, N, or P. */
    v->gear =
        m->reverse_valid && m->reverse ? IAP2_VEHICLE_GEAR_REVERSE : IAP2_VEHICLE_GEAR_UNKNOWN;
}
static int nmea(struct cm_vehicle_session *s, const struct cm_vehicle_nmea *value, unsigned type,
                uint64_t *sent, cm_vehicle_emit emit, void *context) {
    if (!(s->location_requested & type) || !value->revision || value->revision == *sent ||
        !fresh(s->now, value->observed_ms, CM_VEHICLE_NMEA_FRESH_MS) ||
        iap2_vehicle_nmea_type(value->sentence, value->size) != type) {
        return 0;
    }
    unsigned char frame[IAP2_CONTROL_CSM_HEADER_BYTES + IAP2_CONTROL_TLV_HEADER_BYTES +
                        IAP2_VEHICLE_NMEA_MAX_BYTES + 1];
    size_t n = iap2_vehicle_encode_nmea(value->sentence, value->size, frame, sizeof(frame));
    int rc = n ? emit(context, frame, n) : 0;
    if (rc > 0) {
        *sent = value->revision;
    }
    return rc;
}
int cm_vehicle_session_observe(struct cm_vehicle_session *s, uint64_t epoch,
                               const struct cm_vehicle_measurements *m, uint64_t now) {
    if (!s->epoch || epoch != s->epoch || !m) {
        return 0;
    }
    if (now < s->now) {
        cp_log_puts("vehicle_session=clock_rollback action=reset");
        cm_vehicle_session_reset(s);
        return -1;
    }
    s->now = now;
    if (m->generation != s->source_generation) {
        source_reset(s, m->generation);
    }
    if (!m->generation) {
        s->sample_count = 0;
        return 0;
    }
    if (s->location_requested & IAP2_LOCATION_SPEED) {
        sample(s, m);
    }
    return 1;
}
static void speed_log(const struct cm_vehicle_session *s, const struct cm_vehicle_measurements *m,
                      uint64_t now) {
    unsigned low = s->samples[0].speed_mm_s, high = low;
    for (unsigned i = 1; i < s->sample_count; ++i) {
        unsigned speed = s->samples[i].speed_mm_s;
        if (speed < low) {
            low = speed;
        }
        if (speed > high) {
            high = speed;
        }
    }
    cp_log_printf("vehicle_session=pascd epoch=%llu now_ms=%llu samples=%u span_ms=%llu "
                  "min_mm_s=%u max_mm_s=%u source_age_ms=%llu standstill_fallback=%u\n",
                  (unsigned long long)s->epoch, (unsigned long long)now, s->sample_count,
                  (unsigned long long)(s->samples[s->sample_count - 1].monotonic_ms -
                                       s->samples[0].monotonic_ms),
                  low, high,
                  (unsigned long long)(m->speed_valid && now >= m->speed_observed_ms
                                           ? now - m->speed_observed_ms
                                           : 0),
                  !(m->speed_valid && fresh(now, m->speed_observed_ms, CM_VEHICLE_SPEED_FRESH_MS)));
}
int cm_vehicle_session_tick(struct cm_vehicle_session *s, uint64_t epoch,
                            const struct cm_vehicle_measurements *m, uint64_t now,
                            cm_vehicle_emit emit, void *context) {
    int observed = cm_vehicle_session_observe(s, epoch, m, now);
    if (observed <= 0 || !emit) {
        return observed < 0 ? -1 : 0;
    }
    if (now < s->retry_at) {
        return 0;
    }
    unsigned char frame[1024];
    size_t n = iap2_vehicle_encode_status(&m->status, s->status_requested, frame, sizeof(frame));
    int changed = n != s->sent_status_size || (n && memcmp(s->sent_status, frame, n));
    if (!n) {
        /* Forget invalidated fields, so revalidation at the old value emits
         * a fresh initial snapshot. No zero or undocumented invalid TLV. */
        s->sent_status_size = 0;
    } else if (changed &&
               (!s->status_sent || now - s->status_at >= CM_VEHICLE_STATUS_INTERVAL_MS)) {
        int rc = emit(context, frame, n);
        if (rc > 0) {
            memcpy(s->sent_status, frame, n);
            s->sent_status_size = n;
            s->status_sent = 1;
            s->status_at = now;
        } else if (!rc) {
            s->retry_at = now + CM_VEHICLE_RETRY_INTERVAL_MS;
        }
        return rc;
    }
    if (s->sample_count && now - s->speed_at >= CM_VEHICLE_STATUS_INTERVAL_MS) {
        n = iap2_vehicle_encode_speed(s->samples, s->sample_count, frame, sizeof(frame));
        int rc = n ? emit(context, frame, n) : 0;
        if (rc > 0) {
            if (!s->speed_logged || now - s->speed_log_at >= CM_VEHICLE_LOG_INTERVAL_MS) {
                s->speed_logged = 1;
                s->speed_log_at = now;
                speed_log(s, m, now);
            }
            s->sample_count = 0;
            s->speed_at = now;
        } else if (!rc) {
            s->retry_at = now + CM_VEHICLE_RETRY_INTERVAL_MS;
        }
        return rc;
    }
    int rc = nmea(s, &m->gga, IAP2_LOCATION_GPGGA, &s->gga_sent, emit, context);
    if (!rc && now >= s->retry_at) {
        rc = nmea(s, &m->rmc, IAP2_LOCATION_GPRMC, &s->rmc_sent, emit, context);
    }
    if (!rc) {
        s->retry_at = now + CM_VEHICLE_RETRY_INTERVAL_MS;
    }
    return rc;
}
