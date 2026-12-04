#ifndef CM_PRIVATE_DATA_H
#define CM_PRIVATE_DATA_H
/* Keep identity/auth erasure observable even when a local buffer goes dead. */
static inline void cm_private_wipe(void *pointer, unsigned size) {
    volatile unsigned char *p = pointer;
    while (size--)
        *p++ = 0;
}
#endif
