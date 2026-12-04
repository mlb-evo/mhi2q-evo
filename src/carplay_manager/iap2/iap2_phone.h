#ifndef IAP2_PHONE_H
#define IAP2_PHONE_H
#include "../../common/iap2/iap2_messages.h"
#include "../../common/iap2/iap2_control_codec.h"
#include <stdint.h>
/* Application bounds, not wire limits. Oversize input is rejected atomically. */
#define IAP2_PHONE_TEXT_BYTES 256u
#define IAP2_PHONE_CALL_LIMIT 8u
#define IAP2_PHONE_FIELD_LIMIT 18u
#define IAP2_PHONE_TRUE 1u
#define IAP2_PHONE_REJECTION_LOG_LIMIT 8u
#define IAP2_CALL_DISCONNECT_REASON_MAX 2u
#define IAP2_PHONE_FAMILY_COUNT 3u
#define IAP2_PHONE_SIGNAL_MAX 5u
#define IAP2_PHONE_REGISTRATION_MAX 6u
#define IAP2_PHONE_BATTERY_MAX 100u
enum iap2_phone_family { IAP2_PHONE_COMMUNICATIONS, IAP2_PHONE_CALLS, IAP2_PHONE_POWER };
enum iap2_communications_field {
    IAP2_COM_SIGNAL = 0,
    IAP2_COM_REGISTRATION = 1,
    IAP2_COM_AIRPLANE = 2,
    IAP2_COM_CARRIER = 4,
    IAP2_COM_CELLULAR = 5
};
enum iap2_call_field {
    IAP2_CALL_REMOTE = 0,
    IAP2_CALL_NAME = 1,
    IAP2_CALL_STATUS = 2,
    IAP2_CALL_DIRECTION = 3,
    IAP2_CALL_UUID = 4,
    IAP2_CALL_DISCONNECT_REASON = 11
};
enum iap2_call_status {
    IAP2_CALL_DISCONNECTED = 0,
    IAP2_CALL_SENDING = 1,
    IAP2_CALL_RINGING = 2,
    IAP2_CALL_CONNECTING = 3,
    IAP2_CALL_ACTIVE = 4,
    IAP2_CALL_HELD = 5,
    IAP2_CALL_DISCONNECTING = 6
};
enum iap2_call_direction { IAP2_CALL_UNKNOWN = 0, IAP2_CALL_INCOMING = 1, IAP2_CALL_OUTGOING = 2 };
enum iap2_power_field { IAP2_POWER_EXTERNAL = 4, IAP2_POWER_CHARGING = 5, IAP2_POWER_LEVEL = 6 };
enum iap2_charging_state {
    IAP2_CHARGING_DISABLED = 0,
    IAP2_CHARGING_ACTIVE = 1,
    IAP2_CHARGING_COMPLETE = 2
};
#define IAP2_PHONE_PRESENT(tag) (1u << (tag))
#define IAP2_COM_REQUIRED                                                                          \
    (IAP2_PHONE_PRESENT(IAP2_COM_SIGNAL) | IAP2_PHONE_PRESENT(IAP2_COM_REGISTRATION) |             \
     IAP2_PHONE_PRESENT(IAP2_COM_AIRPLANE) | IAP2_PHONE_PRESENT(IAP2_COM_CARRIER))
struct iap2_phone_communications {
    unsigned present, signal, registration, airplane, cellular;
    char carrier[IAP2_PHONE_TEXT_BYTES];
};
struct iap2_phone_call {
    unsigned present, status, direction, disconnect_reason;
    char remote[IAP2_PHONE_TEXT_BYTES], name[IAP2_PHONE_TEXT_BYTES], uuid[IAP2_PHONE_TEXT_BYTES];
};
struct iap2_phone_calls {
    unsigned valid, count;
    struct iap2_phone_call items[IAP2_PHONE_CALL_LIMIT];
};
struct iap2_phone_power {
    unsigned present, external, charging, level;
};
struct iap2_phone_update {
    enum iap2_phone_family family;
    union {
        struct iap2_phone_communications communications;
        struct iap2_phone_call call;
        struct iap2_phone_power power;
    } value;
};
struct iap2_phone_state {
    struct iap2_phone_communications communications;
    struct iap2_phone_calls calls;
    struct iap2_phone_power power;
    uint64_t revisions[IAP2_PHONE_FAMILY_COUNT];
};
/* Unknown TLVs are skipped. Unknown known-field enums, duplicate known fields,
 * invalid UTF-8 and lengths reject the entire update, leaving state unchanged. */
int iap2_phone_decode(unsigned id, const unsigned char *, size_t, struct iap2_phone_update *);
/* Returns the update family on success. Rejection leaves state and family untouched. */
int iap2_phone_apply_message(struct iap2_phone_state *, unsigned id, const unsigned char *, size_t,
                             enum iap2_phone_family *);
int iap2_phone_communications_valid(const struct iap2_phone_communications *);
#endif
