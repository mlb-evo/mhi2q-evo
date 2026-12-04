#ifndef CP_AES_H
#define CP_AES_H
#include <stddef.h>
#include <stdint.h>
enum { CP_AES_KEY_BYTES = 16, CP_AES_BLOCK_BYTES = 16 };
/* P5092 AES_CTR_Final wipes 0x11c bytes; aligned space also covers CBCFrame.
 * This is the exported crypto ABI, never a firmware session object. */
typedef union {
    uint64_t alignment;
    uint8_t bytes[0x120];
} cp_aes_context;
typedef struct {
    int32_t (*init)(void *, const void *, const void *);
    int32_t (*update)(void *, const void *, size_t, void *);
    void (*final)(void *);
    uint8_t key[CP_AES_KEY_BYTES], iv[CP_AES_BLOCK_BYTES];
} cp_aes_ctr_api;
/* Returns zero on success. Library code remains loaded for context lifetime. */
int cp_aes_ctr_load(cp_aes_ctr_api *);
#endif
