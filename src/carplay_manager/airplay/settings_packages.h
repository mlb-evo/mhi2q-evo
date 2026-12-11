#ifndef AIRPLAY_SETTINGS_PACKAGES_H
#define AIRPLAY_SETTINGS_PACKAGES_H
#include <stddef.h>
#include <stdint.h>
/* Data-stream packages, independent of the transport's record protection. */
enum {
    AP_SETTINGS_HEADER_BYTES = 32,
    AP_SETTINGS_SIZE_BYTES = 4,
    AP_SETTINGS_TYPE_OFFSET = 4,
    AP_SETTINGS_TYPE_BYTES = 12,
    AP_SETTINGS_SEQUENCE_OFFSET = 20,
    AP_SETTINGS_SEQUENCE_BYTES = 8,
    AP_SETTINGS_PACKAGE_MAX_BYTES = 8 * 1024 * 1024
};
#define AP_SETTINGS_SYNC "sync"
#define AP_SETTINGS_REPLY "rply"
typedef int (*ap_settings_output_fn)(void *, const unsigned char *, size_t);
struct ap_settings_packages {
    unsigned char header[AP_SETTINGS_HEADER_BYTES];
    size_t header_used, body_left;
    unsigned failed;
    uint64_t packages, replies;
};
void ap_settings_packages_init(struct ap_settings_packages *);
void ap_settings_packages_clear(struct ap_settings_packages *);
int ap_settings_packages_feed(struct ap_settings_packages *, const unsigned char *, size_t,
                              ap_settings_output_fn, void *);
int ap_settings_packages_complete(const struct ap_settings_packages *);
#endif
