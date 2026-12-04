#ifndef VS_SCREEN_AEAD_H
#define VS_SCREEN_AEAD_H
#include <stddef.h>
#include <stdint.h>
#include "../common/carplay_video/screen_protocol.h"
/* Screen AEAD profile: HKDF and ChaCha20-Poly1305. No transport ownership.
 * Currently selected for type110/111 sessions negotiated by wireless_receiver.
 * Verified with independent host vectors; real-phone validation is separate.
 * Caller assembles a complete 128-byte header and sealed body, bounds memory,
 * and validates codec configuration separately. Never feeds unverified bytes
 * to a decoder. Input/output buffers must not overlap. */
typedef struct {
    unsigned char key[32];
    uint64_t counter;
    unsigned active, exhausted;
} VSScreenAEAD;
/* Bounds and validates every length-prefixed AVC NAL, without modifying bytes. */
int vs_screen_frame_validate(unsigned width, const unsigned char *, size_t);
int vs_screen_aead_init(VSScreenAEAD *, const unsigned char shared[32], uint64_t connection_id);
void vs_screen_aead_clear(VSScreenAEAD *);
/* Frame opcode 0 only. Authenticates the entire header and returns H.264
 * length-prefixed output for APV1. Width comes from validated avcC (1, 2, 4).
 * Errors wipe the session key and require a new key epoch, never a retry
 * with counter zero. */
int vs_screen_aead_decrypt_frame(VSScreenAEAD *, unsigned width,
                                 const unsigned char header[CV_FRAME_HEADER_BYTES],
                                 const unsigned char *, size_t, unsigned char *, size_t, size_t *);
#endif
