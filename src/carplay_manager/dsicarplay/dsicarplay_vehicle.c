#define _POSIX_C_SOURCE 200809L
#include "dsicarplay_internal.h"
#include "../../common/async_log.h"
#include "../../common/wireless_file.h"
#include <stdio.h>
#include <time.h>
#include <string.h>
int dsicarplay_vehicle_snapshot(struct dsicarplay_provider *d, struct cm_vehicle_measurements *out,
                                struct cm_vehicle_identity *identity) {
    if (!d) {
        if (out) {
            memset(out, 0, sizeof(*out));
        }
        if (identity) {
            memset(identity, 0, sizeof(*identity));
        }
        return 0;
    }
    pthread_mutex_lock(&d->mutex);
    int available = d->native_started && !d->stopping && !d->native_failed;
    if (available) {
        cm_vehicle_provider_snapshot(&d->vehicle, out, identity);
    } else {
        if (out) {
            memset(out, 0, sizeof(*out));
        }
        if (identity) {
            memset(identity, 0, sizeof(*identity));
        }
    }
    pthread_mutex_unlock(&d->mutex);
    return available;
}

#define WD_WARNING_LEASE_PATH "/tmp/carplay-range-warning.lease"
enum { WD_WARNING_LEASE_REFRESH_MS = 500 };

void dsicarplay_vehicle_warning_lease(struct dsicarplay_provider *d, uint64_t epoch,
                                      unsigned requested_fields, uint64_t now) {
    if (!d || !epoch) {
        return;
    }
    pthread_mutex_lock(&d->mutex);
    int current = d->native && d->phone_open && d->phone_epoch == epoch;
    int same = d->vehicle_warning_epoch == epoch;
    int enabled = current && d->native_started && !d->stopping && !d->native_failed &&
                  (requested_fields & IAP2_VEHICLE_RANGE_WARNING) && d->vehicle.raw.tank_present &&
                  cm_vehicle_dsi_valid(d->vehicle.raw.tank_validity);
    if ((!current && !same) || (same && (enabled ? d->vehicle_warning_refresh_at > now
                                                 : !d->vehicle_warning_refresh_at))) {
        pthread_mutex_unlock(&d->mutex);
        return;
    }
    d->vehicle_warning_epoch = epoch;
    d->vehicle_warning_refresh_at = enabled ? now + WD_WARNING_LEASE_REFRESH_MS : 0;
    /* The /tmp filesystem rejects rename. Remove the old lease and create a
     * complete new record exclusively. A reader in the gap enables stock UI. */
    if (unlink(WD_WARNING_LEASE_PATH) && errno != ENOENT) {
        cp_log_printf("vehicle_warning_lease=failed operation=unlink errno=%d\n", errno);
    } else if (enabled) {
        struct timespec ts;
        if (clock_gettime(CLOCK_REALTIME, &ts)) {
            cp_log_printf("vehicle_warning_lease=failed operation=clock_realtime errno=%d\n",
                          errno);
        } else {
            char record[32];
            unsigned long long millis =
                (unsigned long long)ts.tv_sec * 1000u + (unsigned)ts.tv_nsec / 1000000u;
            int length = snprintf(record, sizeof(record), "%llu\n", millis);
            struct wf_error error;
            if (length > 0 && (size_t)length < sizeof(record) &&
                !wf_new(WD_WARNING_LEASE_PATH, (const unsigned char *)record, (size_t)length, 0644,
                        0, &error)) {
                cp_log_printf("vehicle_warning_lease=failed operation=%s errno=%d\n",
                              error.operation, error.number);
            }
        }
    }
    pthread_mutex_unlock(&d->mutex);
}
