#ifndef WIRELESS_RECEIVER_FIXTURE_H
#define WIRELESS_RECEIVER_FIXTURE_H
/* Synthetic HMI configuration, supplied through the real DSI model API.
 * Include after wireless_receiver.c; never linked into a QNX build. */
#include <assert.h>
#include "wlan_platform_fixture.h"
static inline struct dm_configuration receiver_fixture_configuration(void) {
    struct dm_configuration config = {0};
    config.resolution = DM_RESOLUTION_1024;
    config.width = DM_PRESET_1024_WIDTH;
    config.height = DM_PRESET_1024_HEIGHT;
    config.input_features = DM_INPUT_KNOB;
    strcpy(config.name, "Fixture HMI");
    return config;
}
static inline void receiver_fixture_profile(struct receiver *r) {
    struct dm_configuration config = receiver_fixture_configuration();
    const char *mac = "02:00:00:00:00:01";
    strcpy(r->device_id, mac);
    strcpy(r->info_bluetooth_id, mac);
    receiver_fixture_platform_set(r, dsicarplay_start_extended(NULL, 1, NULL));
    assert(receiver_fixture_dsi(r) && carplay_info_identity(&r->writer, mac, &r->info_n));
    memcpy(r->info, r->writer.bytes, r->info_n);
    assert(!wlan_hmi_info(r)); /* No startService configuration yet. */
    assert(dsicarplay_configuration_for(receiver_fixture_dsi(r), 0,
                                        dsicarplay_attempt_generation(receiver_fixture_dsi(r)),
                                        &config) == WD_OK);
    assert(wlan_hmi_info(r));
}
#endif
