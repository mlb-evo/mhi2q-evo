#ifndef CM_IAP2_SUBSCRIPTIONS_H
#define CM_IAP2_SUBSCRIPTIONS_H
#include <stddef.h>

/* Subscription table order and transport policy; these are not wire tags.
 * Network and physical USB application sessions share these subscriptions.
 * Phone lists follow route guidance so earlier entries retain their order. */
enum iap2_carplay_subscription_index {
    IAP2_CARPLAY_SUBSCRIPTION_NOW_PLAYING,
    IAP2_CARPLAY_SUBSCRIPTION_POWER,
    IAP2_CARPLAY_SUBSCRIPTION_COMMUNICATIONS,
    IAP2_CARPLAY_SUBSCRIPTION_CALL_STATE,
    IAP2_CARPLAY_SUBSCRIPTION_ROUTE_GUIDANCE,
    IAP2_CARPLAY_SUBSCRIPTION_LISTS,
    IAP2_CARPLAY_SUBSCRIPTION_COUNT
};
size_t iap2_carplay_subscription(unsigned, unsigned char *, size_t);
/* StopRouteGuidanceUpdates for the advertised RouteGuidanceDisplayComponent. */
size_t iap2_carplay_route_guidance_stop(unsigned char *, size_t);
/* Complete Stop batch for the successfully completed subscription prefix. */
size_t iap2_carplay_subscription_stops(unsigned, unsigned char *, size_t);
#endif
