#ifndef CP_FILEPLAYER_ENTRY_PROTOCOL_H
#define CP_FILEPLAYER_ENTRY_PROTOCOL_H

#include <stdint.h>

/* Private HMI/preload extension, NOT a stock DSI or AirPlay message.
 * requestFullyQualifiedName(tag | nonce) replies with the same request ID and
 * a fixed-width hex snapshot for FENCE or ID; URL redeems an ID snapshot ticket
 * and replies with the captured URL. All three echo their original request ID.
 * FENCE precedes URL submission; ID and URL share a nonce and are bound to the
 * exact native bus/client/wrapper. Native IDs may reset/repeat across sessions.
 * The extension is disabled once native IDs reach its reserved namespace.
 * Mirror in com.luka.carplay.playback.NativeEntrySource. */
#define FP_ENTRY_FENCE_TAG UINT64_C(0x4350465000000000)
#define FP_ENTRY_ID_TAG UINT64_C(0x4350465100000000)
#define FP_ENTRY_URL_TAG UINT64_C(0x4350465200000000)
#define FP_ENTRY_FENCE_MASK UINT64_C(0xffffffff00000000)
#define FP_ENTRY_NONCE_MASK UINT64_C(0x00000000ffffffff)
enum {
    FP_ENTRY_FENCE_HEX_BYTES = 16,
    FP_ENTRY_FENCE_TEXT_BYTES = FP_ENTRY_FENCE_HEX_BYTES + 1,
    FP_ENTRY_FENCE_HEX_BITS = 4,
    FP_ENTRY_FENCE_HEX_MASK = 15
};

#endif
