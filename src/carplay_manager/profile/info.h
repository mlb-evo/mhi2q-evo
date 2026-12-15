#ifndef CARPLAY_INFO_H
#define CARPLAY_INFO_H
#include "../airplay/plist.h"
#include "modes.h"
/* Stable P5092 capabilities, constructed in memory; never read a plist file.
 * device_id and bluetooth_id are MAC-format endpoint identities, not pair IDs.
 * transport MAC is a separate object, refreshed from the bound interface. */
/* CarPlay-specific names: Communications Plug-in 280.33.8, AirPlayCommon.h,
 * Features section (not independently verified against the P5092 binary):
 * https://github.com/maaiika/Carplay/blob/master/Sources/AirPlayCommon.h
 * Photo/slideshow/cache/metadata names retain the OpenAirPlay receiver map:
 * https://github.com/openairplay/openairplay/blob/master/openairplay/receiver_device.py
 * Keep unresolved bits numbered. Advertising a feature does not establish
 * implementation support. Bonjour and /info share this profile. */
#define WI_FEATURE_PHOTO (UINT64_C(1) << 1)           /* Photo support (OpenAirPlay). */
#define WI_FEATURE_SLIDESHOW (UINT64_C(1) << 5)       /* Slideshow support (OpenAirPlay). */
#define WI_FEATURE_UNKNOWN_BIT_6 (UINT64_C(1) << 6)   /* Meaning unconfirmed. */
#define WI_FEATURE_SCREEN (UINT64_C(1) << 7)          /* Screen mirroring. */
#define WI_FEATURE_ROTATE (UINT64_C(1) << 8)          /* Rotation during screen mirroring. */
#define WI_FEATURE_AUDIO (UINT64_C(1) << 9)           /* Audio support. */
#define WI_FEATURE_UNKNOWN_BIT_10 (UINT64_C(1) << 10) /* Meaning unconfirmed. */
#define WI_FEATURE_REDUNDANT_AUDIO                                                                 \
    (UINT64_C(1) << 11) /* Redundant packets for audio loss recovery. */
#define WI_FEATURE_PHOTO_CACHING (UINT64_C(1) << 13)     /* Photo caching (OpenAirPlay). */
#define WI_FEATURE_METADATA_1 (UINT64_C(1) << 15)        /* MetadataFeatures bit1 (OpenAirPlay). */
#define WI_FEATURE_METADATA_2 (UINT64_C(1) << 16)        /* MetadataFeatures bit2 (OpenAirPlay). */
#define WI_FEATURE_METADATA_0 (UINT64_C(1) << 17)        /* MetadataFeatures bit0 (OpenAirPlay). */
#define WI_FEATURE_AUDIO_PCM (UINT64_C(1) << 18)         /* Uncompressed PCM audio. */
#define WI_FEATURE_AUDIO_AAC_LC (UINT64_C(1) << 20)      /* AAC-LC audio compression. */
#define WI_FEATURE_AUDIO_UNENCRYPTED (UINT64_C(1) << 22) /* Unencrypted audio support. */
/* OpenAirPlay issue12 observes FairPlay-v2 selection with this bit in Windows
 * iTunes; the feature's exact meaning in CarPlay remains unconfirmed. */
#define WI_FEATURE_UNKNOWN_BIT_25 (UINT64_C(1) << 25)
#define WI_FEATURE_AUDIO_AES_128_MFI_SAP_V1                                                        \
    (UINT64_C(1) << 26)                               /* Audio key via MFi-SAPv1 (AES-128). */
#define WI_FEATURE_PAIRING (UINT64_C(1) << 27)        /* Pairing support. */
#define WI_FEATURE_UNKNOWN_BIT_28 (UINT64_C(1) << 28) /* Meaning unconfirmed. */
/* Unified AirPlay/RAOP Bonjour advertisement; RAOP service is for compatibility. */
#define WI_FEATURE_UNIFIED_BONJOUR (UINT64_C(1) << 30)
#define WI_FEATURE_RESERVED_BIT_31                                                                 \
    (UINT64_C(1) << 31)                    /* Reserved to avoid client sign-bit bugs.              \
                                            */
#define WI_FEATURE_CAR (UINT64_C(1) << 32) /* Car support in the CarPlay-specific header. */
#define WI_FEATURE_CARPLAY_CONTROL (UINT64_C(1) << 37) /* CarPlayControl connection initiation. */
#define WI_FEATURE_HK_PAIRING_AND_ENCRYPT (UINT64_C(1) << 38) /* Control-channel encryption. */
/* Exact retained reference /info mask: definitions above are not all enabled. */
#define WI_CARPLAY_FEATURES                                                                        \
    (WI_FEATURE_PHOTO | WI_FEATURE_SLIDESHOW | WI_FEATURE_UNKNOWN_BIT_6 | WI_FEATURE_SCREEN |      \
     WI_FEATURE_AUDIO | WI_FEATURE_UNKNOWN_BIT_10 | WI_FEATURE_REDUNDANT_AUDIO |                   \
     WI_FEATURE_PHOTO_CACHING | WI_FEATURE_METADATA_1 | WI_FEATURE_METADATA_2 |                    \
     WI_FEATURE_METADATA_0 | WI_FEATURE_AUDIO_AAC_LC | WI_FEATURE_AUDIO_UNENCRYPTED |              \
     WI_FEATURE_UNKNOWN_BIT_25 | WI_FEATURE_AUDIO_AES_128_MFI_SAP_V1 | WI_FEATURE_UNKNOWN_BIT_28 | \
     WI_FEATURE_UNIFIED_BONJOUR | WI_FEATURE_CAR | WI_FEATURE_CARPLAY_CONTROL |                    \
     WI_FEATURE_HK_PAIRING_AND_ENCRYPT)
#define WI_DISPLAY_FEATURE_KNOB 2u
#define WI_STATUS_FLAGS 4u
#define WI_INPUT_TOUCHPAD 3u
#define WI_MAC_BYTES 6u
#define WI_MAC_GROUP_BYTES 3u
#define WI_MAC_TEXT_BYTES (WI_MAC_BYTES * WI_MAC_GROUP_BYTES - 1u)
#define WI_MAC_STRING_BYTES (WI_MAC_TEXT_BYTES + 1u)
#define WI_MAC_MULTICAST_MASK 1u
#define WI_BLUETOOTH_ARGUMENT_PREFIX "--bluetooth-id="
#define WI_MAIN_UUID "e5f7a68d-7b0f-4305-984b-974f677a150b"
#define WI_CLUSTER_UUID "5d91c446-7028-4ab8-a12b-9d9b771c0111"
#define WI_SOURCE_VERSION "950.7.1"
/* User-requested stock P5092 USB advertisement. Enabling these bits does not
 * establish new rotation, redundant/encrypted audio or discovery backends. */
#define WI_WIRED_FEATURES                                                                          \
    (WI_FEATURE_SCREEN | WI_FEATURE_CAR | WI_FEATURE_AUDIO | WI_FEATURE_AUDIO_PCM |                \
     WI_FEATURE_AUDIO_UNENCRYPTED | WI_FEATURE_ROTATE | WI_FEATURE_REDUNDANT_AUDIO |               \
     WI_FEATURE_AUDIO_AES_128_MFI_SAP_V1 | WI_FEATURE_UNIFIED_BONJOUR)
enum carplay_info_transport { CARPLAY_INFO_WIRED, CARPLAY_INFO_WIRELESS };
struct carplay_info_device {
    char device[WI_MAC_STRING_BYTES];
};
int carplay_info_mac_valid(const char *);
int carplay_info_device_init(struct carplay_info_device *, const unsigned char mac[WI_MAC_BYTES]);
uint64_t carplay_info_features(enum carplay_info_transport);
#define WI_MODEL "AUDI 7369"
/* Bonjour encodes the shared uint64 features as low,high hexadecimal words. */
#define WI_BONJOUR_FEATURE_WORD_BITS 32u
#define WI_BONJOUR_FEATURE_TEXT_BYTES sizeof("0xffffffff,0xffffffff")
#define WI_FIELD_ADJACENT_VIEW_AREAS "adjacentViewAreas"
#define WI_FIELD_APP_STATE_ID "appStateID"
#define WI_FIELD_APP_STATES "appStates"
#define WI_FIELD_AUDIO_FORMATS "audioFormats"
#define WI_FIELD_AUDIO_LATENCIES "audioLatencies"
/* Reference declaration for compatibility testing; not measured HU latency. */
#define WI_REFERENCE_AUDIO_LATENCY_MICROS 0u
/* Exact saved P5092 USB declarations; not measured project pipeline delays. */
#define WI_WIRED_INPUT_LATENCY_MICROS 95000u
#define WI_WIRED_VOICE_INPUT_LATENCY_MICROS 85000u
#define WI_WIRED_OUTPUT_LATENCY_MICROS 80000u
#define WI_FIELD_INPUT_LATENCY_MICROS "inputLatencyMicros"
#define WI_FIELD_OUTPUT_LATENCY_MICROS "outputLatencyMicros"
#define WI_FIELD_AUDIO_INPUT_FORMATS "audioInputFormats"
#define WI_FIELD_MAIN_BUFFERED_INFO "mainBufferedInfo"
#define WI_SESSION_FEATURE_MAIN_BUFFERED "mainBuffered"
#define WI_FIELD_AUDIO_OUTPUT_FORMATS "audioOutputFormats"
#define WI_FIELD_BLUETOOTH_IDS "bluetoothIDs"
#define WI_FIELD_BORROW_CONSTRAINT "borrowConstraint"
#define WI_FIELD_DEVICE_ID "deviceID"
#define WI_FIELD_DISPLAY_UUID "displayUUID"
#define WI_FIELD_DISPLAYS "displays"
#define WI_FIELD_EXTENDED_FEATURES "extendedFeatures"
/* Reference capability declaration; on-unit behavior remains to be validated. */
#define WI_EXTENDED_FEATURE_VOCODER_INFO "vocoderInfo"
#define WI_EXTENDED_FEATURE_ENHANCED_REQUEST_CAR_UI "enhancedRequestCarUI"
#define WI_FIELD_FEATURES "features"
#define WI_FIELD_HEIGHT_PHYSICAL "heightPhysical"
#define WI_FIELD_HEIGHT_PIXELS "heightPixels"
#define WI_FIELD_HID_COUNTRY_CODE "hidCountryCode"
#define WI_FIELD_HID_DESCRIPTOR "hidDescriptor"
#define WI_FIELD_HID_DEVICES "hidDevices"
#define WI_FIELD_HID_PRODUCT_ID "hidProductID"
#define WI_FIELD_HID_VENDOR_ID "hidVendorID"
#define WI_FIELD_INITIAL_URL "initialURL"
#define WI_FIELD_INITIAL_VIEW_AREA "initialViewArea"
#define WI_FIELD_KEEP_ALIVE_LOW_POWER "keepAliveLowPower"
#define WI_FIELD_KEEP_ALIVE_SEND_STATS_AS_BODY "keepAliveSendStatsAsBody"
#define WI_FIELD_LIMITED_UI "limitedUI"
#define WI_FIELD_MAC_ADDRESS "macAddress"
#define WI_FIELD_MANUFACTURER "manufacturer"
#define WI_FIELD_MAX_FPS "maxFPS"
#define WI_FIELD_MODEL "model"
#define WI_FIELD_MODES "modes"
#define WI_FIELD_NAME "name"
#define WI_FIELD_NIGHT_MODE "nightMode"
#define WI_FIELD_OEM_ICON "oemIcon"
#define WI_FIELD_OEM_ICON_LABEL "oemIconLabel"
#define WI_FIELD_OEM_ICON_VISIBLE "oemIconVisible"
#define WI_FIELD_ORIGIN_XPIXELS "originXPixels"
#define WI_FIELD_ORIGIN_YPIXELS "originYPixels"
#define WI_FIELD_PRIMARY_INPUT_DEVICE "primaryInputDevice"
#define WI_FIELD_RESOURCE_ID "resourceID"
#define WI_FIELD_RESOURCES "resources"
#define WI_FIELD_RIGHT_HAND_DRIVE "rightHandDrive"
#define WI_FIELD_SAFE_AREA "safeArea"
#define WI_FIELD_SOURCE_VERSION "sourceVersion"
#define WI_FIELD_SPEECH_MODE "speechMode"
#define WI_FIELD_STATE "state"
#define WI_FIELD_STATUS_FLAGS "statusFlags"
#define WI_FIELD_TAKE_CONSTRAINT "takeConstraint"
#define WI_FIELD_TRANSFER_PRIORITY "transferPriority"
#define WI_FIELD_TRANSFER_TYPE "transferType"
#define WI_FIELD_TYPE "type"
#define WI_FIELD_UNBORROW_CONSTRAINT "unborrowConstraint"
#define WI_FIELD_UUID "uuid"
#define WI_FIELD_VIEW_AREAS "viewAreas"
#define WI_FIELD_WIDTH_PHYSICAL "widthPhysical"
#define WI_FIELD_WIDTH_PIXELS "widthPixels"
int carplay_info_feature_text(enum carplay_info_transport, char *, size_t);
/* Bootstrap identity only, for resolving the live interface MAC before HMI.
 * Never serve this record as the full AirPlay /info profile. */
int carplay_info_identity(struct bp_writer *, const char *device_id, size_t *size);
/* Geometry/input contract shared by the profile and native session admission. */
int carplay_info_configuration_valid(const struct dm_configuration *);
/* Single /info builder. Wireless requires validated HMI configuration; wired
 * exposes validated HMI screen/knob/modes and the implemented PCM output formats. */
int carplay_info_build_session(struct bp_writer *, enum carplay_info_transport, const char *,
                               const char *, unsigned, const struct dm_configuration *,
                               unsigned main_buffered, unsigned playback_allowed, size_t *);
int carplay_info_build(struct bp_writer *, enum carplay_info_transport, const char *, const char *,
                       unsigned, const struct dm_configuration *, size_t *);
#endif
