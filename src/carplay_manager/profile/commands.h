#ifndef CARPLAY_COMMANDS_H
#define CARPLAY_COMMANDS_H
/* AirPlay command fields observed in xcertplay AirPlaySession.handleCommand.
 * Ownership numbers are logged as supplied, without unconfirmed HU mappings. */
#define WC_IAP_SEND_MESSAGE "iAPSendMessage"
#define WC_DATA "data"
#define WC_PATH "/command"
#define WC_HID_SET_INPUT_MODE "hidSetInputMode"
#define WC_HID_INPUT_MODE "hidInputMode"
#define WC_MODES_CHANGED "modesChanged"
#define WC_DISABLE_BLUETOOTH "disableBluetooth"
#define WC_DISABLE_BLUETOOTH_LEGACY "disable-bluetooth"
#define WC_TYPE "type"
#define WC_PARAMS "params"
#define WC_DEVICE_ID "deviceID"
#define WC_BLUETOOTH_ADDRESS_BYTES 17u
#define WC_RESOURCES "resources"
#define WC_RESOURCE_ID "resourceID"
#define WC_ENTITY "entity"
#define WC_PERMANENT_ENTITY "permanentEntity"
/* Local diagnostic output bound, not a protocol limit. */
#define WC_RESOURCE_LOG_LIMIT 16u
#endif
