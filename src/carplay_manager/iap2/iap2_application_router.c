#include "iap2_application_router.h"
#include "../../common/iap2/iap2_application_profile.h"
#include "../../common/iap2/route_guidance.h"
#include <string.h>

static unsigned read_u16(const unsigned char *p) {
    return (unsigned)p[0] << 8 | p[1];
}
static int phone_message(unsigned id) {
    return id == IAP2_MSG_POWER_UPDATE || id == IAP2_MSG_COMMUNICATIONS_UPDATE ||
           id == IAP2_MSG_CALL_STATE_UPDATE;
}
void iap2_app_router_reset(struct iap2_app_router *r) {
    memset(r, 0, sizeof(*r));
}
struct iap2_app_result iap2_app_route(struct iap2_app_router *r, const struct iap2_app_sinks *sinks,
                                      int admitted, const unsigned char *message, size_t size) {
    struct iap2_app_result result;
    memset(&result, 0, sizeof(result));
    if (!r || !sinks || !message || size < IAP2_CONTROL_CSM_HEADER_BYTES) {
        return result;
    }
    const unsigned char *payload = message + IAP2_CONTROL_CSM_HEADER_BYTES;
    size_t payload_size = size - IAP2_CONTROL_CSM_HEADER_BYTES;
    unsigned id = read_u16(message + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET);
    result.id = id;
    if (id == IAP2_MSG_NOW_PLAYING_UPDATE) {
        result.kind = IAP2_APP_NOW_PLAYING;
        if (!admitted || !iap2_now_playing_apply_message(&r->now_playing, payload, payload_size)) {
            result.status = IAP2_APP_REJECTED;
        } else if (sinks->now_playing && !sinks->now_playing(sinks->context, &r->now_playing)) {
            result.status = IAP2_APP_SINK_FAILED;
        } else {
            result.status = IAP2_APP_APPLIED;
        }
        return result;
    }
    if (phone_message(id)) {
        result.kind = IAP2_APP_PHONE;
        if (!admitted ||
            !iap2_phone_apply_message(&r->phone, id, payload, payload_size, &result.family)) {
            result.status = IAP2_APP_REJECTED;
        } else if (sinks->phone && !sinks->phone(sinks->context, &r->phone, result.family)) {
            result.status = IAP2_APP_SINK_FAILED;
        } else {
            result.status = IAP2_APP_APPLIED;
        }
        return result;
    }
    if (iap2_rgd_update_message(id)) {
        result.kind = IAP2_APP_ROUTE_GUIDANCE;
        if (admitted && sinks->route_guidance) {
            sinks->route_guidance(sinks->context, id, message, size);
            result.status = IAP2_APP_APPLIED;
        }
        return result;
    }
    if (id == IAP2_MSG_LIST_UPDATE) {
        result.kind = IAP2_APP_PHONE_LISTS;
        if (admitted && sinks->phone_lists) {
            sinks->phone_lists(sinks->context, payload, payload_size);
            result.status = IAP2_APP_APPLIED;
        }
        return result;
    }
    int stub = iap2_application_stub_index(id);
    if (stub >= 0) {
        result.kind = IAP2_APP_STUB;
        if (admitted) {
            result.status = IAP2_APP_APPLIED;
            result.first = !(r->stub_seen & (1u << stub));
            r->stub_seen |= 1u << stub;
        }
    }
    return result;
}
int iap2_app_vehicle_reply_superseded(unsigned request_id, unsigned queued_reply_id) {
    return (queued_reply_id == IAP2_MSG_VEHICLE_STATUS_UPDATE &&
            (request_id == IAP2_MSG_START_VEHICLE_STATUS_UPDATES ||
             request_id == IAP2_MSG_STOP_VEHICLE_STATUS_UPDATES)) ||
           (queued_reply_id == IAP2_MSG_LOCATION_INFORMATION &&
            (request_id == IAP2_MSG_START_LOCATION_INFORMATION ||
             request_id == IAP2_MSG_STOP_LOCATION_INFORMATION));
}
