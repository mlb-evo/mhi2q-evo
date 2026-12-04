#ifndef IAP2_APPLICATION_PROFILE_H
#define IAP2_APPLICATION_PROFILE_H
#include "iap2_messages.h"
#include <stddef.h>
/* Common wired/wireless application declarations from the successful P5092
 * USB Identify. Transport-specific messages/components are appended separately.
 * Some application capabilities are explicit placeholders; see protocol docs. */
/* Stock P5092 protocol metadata, not unit identity or implemented EA services.
 * Host wireless generation reads this same table. Protocol IDs are 1-based. */
static const char *const iap2_application_ea_protocols[] = {
    "com.audi.exlap", "com.audi.carplay.exlap", "com.volkswagen.exlap",
    "com.vwag.infotainment.carplay.exlap"};
#define IAP2_APPLICATION_LOCATION_NAME "CinemoGPSComponent"
static const unsigned iap2_application_sent[] = {IAP2_MSG_START_NOW_PLAYING_UPDATES,
                                                 IAP2_MSG_STOP_NOW_PLAYING_UPDATES,
                                                 IAP2_MSG_START_POWER_UPDATES,
                                                 IAP2_MSG_STOP_POWER_UPDATES,
                                                 IAP2_MSG_POWER_SOURCE_UPDATE,
                                                 IAP2_MSG_START_CALL_STATE_UPDATES,
                                                 IAP2_MSG_STOP_CALL_STATE_UPDATES,
                                                 IAP2_MSG_START_COMMUNICATIONS_UPDATES,
                                                 IAP2_MSG_STOP_COMMUNICATIONS_UPDATES,
                                                 IAP2_MSG_LOCATION_INFORMATION,
                                                 IAP2_MSG_START_MEDIA_LIBRARY_INFORMATION,
                                                 IAP2_MSG_STOP_MEDIA_LIBRARY_INFORMATION,
                                                 IAP2_MSG_START_MEDIA_LIBRARY_UPDATES,
                                                 IAP2_MSG_STOP_MEDIA_LIBRARY_UPDATES,
                                                 IAP2_MSG_START_ROUTE_GUIDANCE_UPDATES,
                                                 IAP2_MSG_STOP_ROUTE_GUIDANCE_UPDATES,
                                                 IAP2_MSG_ACCEPT_CALL,
                                                 IAP2_MSG_END_CALL,
                                                 IAP2_MSG_SWAP_CALLS,
                                                 IAP2_MSG_HOLD_STATUS_UPDATE,
                                                 IAP2_MSG_MUTE_STATUS_UPDATE,
                                                 IAP2_MSG_START_LIST_UPDATES,
                                                 IAP2_MSG_STOP_LIST_UPDATES,
                                                 IAP2_MSG_EA_SESSION_STATUS};
static const unsigned iap2_application_received[] = {IAP2_MSG_DEVICE_INFORMATION_UPDATE,
                                                     IAP2_MSG_DEVICE_LANGUAGE_UPDATE,
                                                     IAP2_MSG_DEVICE_UUID_UPDATE,
                                                     IAP2_MSG_NOW_PLAYING_UPDATE,
                                                     IAP2_MSG_POWER_UPDATE,
                                                     IAP2_MSG_CALL_STATE_UPDATE,
                                                     IAP2_MSG_COMMUNICATIONS_UPDATE,
                                                     IAP2_MSG_START_LOCATION_INFORMATION,
                                                     IAP2_MSG_STOP_LOCATION_INFORMATION,
                                                     IAP2_MSG_MEDIA_LIBRARY_INFORMATION,
                                                     IAP2_MSG_MEDIA_LIBRARY_UPDATE,
                                                     IAP2_MSG_ROUTE_GUIDANCE_UPDATE,
                                                     IAP2_MSG_ROUTE_GUIDANCE_MANEUVER_UPDATE,
                                                     IAP2_MSG_LANE_GUIDANCE_UPDATE,
                                                     IAP2_MSG_LIST_UPDATE,
                                                     IAP2_MSG_START_EA_SESSION,
                                                     IAP2_MSG_STOP_EA_SESSION};

/* Index for a recognized receive placeholder, or -1 for a real/unknown message.
 * A transport owner may log once using this bounded index. No packet values
 * or transport/session state belong to this shared protocol registry. */
static inline int iap2_application_stub_index(unsigned id) {
    if (id == IAP2_MSG_NOW_PLAYING_UPDATE || id == IAP2_MSG_POWER_UPDATE ||
        id == IAP2_MSG_COMMUNICATIONS_UPDATE || id == IAP2_MSG_CALL_STATE_UPDATE ||
        id == IAP2_MSG_START_LOCATION_INFORMATION || id == IAP2_MSG_STOP_LOCATION_INFORMATION ||
        id == IAP2_MSG_ROUTE_GUIDANCE_UPDATE || id == IAP2_MSG_ROUTE_GUIDANCE_MANEUVER_UPDATE ||
        id == IAP2_MSG_LANE_GUIDANCE_UPDATE || id == IAP2_MSG_LIST_UPDATE) {
        return -1;
    }
    for (unsigned i = 0;
         i < sizeof(iap2_application_received) / sizeof(iap2_application_received[0]); ++i) {
        if (id == iap2_application_received[i]) {
            return (int)i;
        }
    }
    return -1;
}
#endif
