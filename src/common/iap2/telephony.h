#ifndef IAP2_TELEPHONY_H
#define IAP2_TELEPHONY_H
#include "iap2_control_codec.h"
#include "iap2_messages.h"
/* ListUpdates fields from Cinemo and iOS accessoryd, upstream 91e301d.
 * Names remain numeric where no semantics are used by this implementation. */
enum iap2_list_start_field {
    IAP2_LIST_START_RECENTS_PROPERTIES = 1,
    IAP2_LIST_START_RECENTS_LIMIT = 3,
    IAP2_LIST_START_COMBINE = 4,
    IAP2_LIST_START_FAVORITES_PROPERTIES = 6,
    IAP2_LIST_START_FAVORITES_LIMIT = 8
};
enum iap2_list_field {
    IAP2_LIST_RECENTS_AVAILABLE = 0,
    IAP2_LIST_RECENT = 1,
    IAP2_LIST_RECENTS_COUNT = 2,
    IAP2_LIST_FAVORITES_AVAILABLE = 5,
    IAP2_LIST_FAVORITE = 6,
    IAP2_LIST_FAVORITES_COUNT = 7
};
enum iap2_list_entry_field {
    IAP2_LIST_INDEX = 0,
    IAP2_LIST_REMOTE = 1,
    IAP2_LIST_NAME = 2,
    IAP2_LIST_LABEL = 3,
    IAP2_LIST_ADDRESS_BOOK_ID = 4,
    IAP2_LIST_SERVICE = 5,
    IAP2_LIST_TYPE = 6,
    IAP2_LIST_TIMESTAMP = 7,
    IAP2_LIST_DURATION = 8,
    IAP2_LIST_OCCURRENCES = 9,
    IAP2_LIST_RECENT_PROPERTY_COUNT = 10,
    IAP2_LIST_FAVORITE_PROPERTY_COUNT = 6
};
enum iap2_list_service { IAP2_LIST_SERVICE_CELLULAR = 1 };
enum iap2_telephony_parameter { IAP2_TELEPHONY_ACTION = 0, IAP2_TELEPHONY_STATUS = 0 };
/* Internal CPHB CMD_TEL contract, mirrored by GatedPhoneService. */
enum carplay_phone_command {
    CARPLAY_PHONE_MUTE = 1,
    CARPLAY_PHONE_HOLD = 2,
    CARPLAY_PHONE_ACCEPT = 3,
    CARPLAY_PHONE_END = 4,
    CARPLAY_PHONE_SWAP = 5
};
#define CARPLAY_PHONE_COMMAND_BYTES 2u
#define CARPLAY_PHONE_COMMAND_CSM_BYTES                                                            \
    (IAP2_CONTROL_CSM_HEADER_BYTES + IAP2_CONTROL_TLV_HEADER_BYTES + 1u)
#endif
