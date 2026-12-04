#ifndef CARPLAY_KNOB_PROTOCOL_H
#define CARPLAY_KNOB_PROTOCOL_H
/* Stock Eso_Knob HID report carried by native DSICarplay input. */
#define CK_REPORT_SIZE 4u
#define CK_BUTTONS 0u
/* Stock descriptor: absolute signed X/Y, relative signed wheel. */
#define CK_X 1u
#define CK_Y 2u
#define CK_WHEEL 3u
#define CK_SELECT 0x01u
/* Saved Eso_Knob: Select bit0, AC Home bit1, AC Back (usage 0x0224) bit2. */
#define CK_HOME 0x02u
#define CK_BACK 0x04u
#define CK_AXIS_MIN (-127)
#define CK_AXIS_MAX 127
#define CK_UUID "68ff68ef-6c8f-4b01-ac10-f0dc993b7185"
#define CK_COMMAND "hidSendReport"
#define CK_FIELD_TYPE "type"
#define CK_FIELD_UUID "uuid"
#define CK_FIELD_REPORT "hidReport"
#endif
