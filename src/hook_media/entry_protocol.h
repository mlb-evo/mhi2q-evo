#ifndef CP_FILEPLAYER_ENTRY_PROTOCOL_H
#define CP_FILEPLAYER_ENTRY_PROTOCOL_H

#include <stdint.h>

/* Private HMI/preload extension, NOT a stock DSI or AirPlay message.
 * requestFullyQualifiedName(tag | nonce) replies with the same request ID and
 * a fixed-width hex snapshot of the native URL-entry counter. Issue this before
 * submitting a URL; only a later native entry can belong to that submission.
 * The extension is disabled once native IDs reach its reserved namespace.
 * Mirror in com.luka.carplay.playback.NativeEntrySource. */
#define FP_ENTRY_FENCE_TAG UINT64_C(0x4350465000000000)
#define FP_ENTRY_FENCE_MASK UINT64_C(0xffffffff00000000)
enum {
    FP_ENTRY_FENCE_HEX_BYTES = 16,
    FP_ENTRY_FENCE_TEXT_BYTES = FP_ENTRY_FENCE_HEX_BYTES + 1,
    FP_ENTRY_FENCE_HEX_BITS = 4,
    FP_ENTRY_FENCE_HEX_MASK = 15
};

#endif
