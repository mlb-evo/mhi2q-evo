#ifndef MFI_SAP_SESSION_BACKEND_H
#define MFI_SAP_SESSION_BACKEND_H
#include <stddef.h>
struct mss_backend {
    void *library, *sap;
    const char *stage;
    int status;
    int (*exchange)(void *, const void *, size_t, unsigned char **, size_t *, unsigned char *);
    int (*decrypt)(void *, const void *, size_t, void *);
    void (*destroy)(void *);
};
/* One retained backend per helper. Failure leaves it safe to close. */
int mss_backend_open(struct mss_backend *);
void mss_backend_close(struct mss_backend *);
#endif
