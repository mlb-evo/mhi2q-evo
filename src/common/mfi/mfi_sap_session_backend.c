#include "mfi_sap_session_backend.h"
#include "mfi_backend.h"
#include "mfi_helper_protocol.h"
#include <dlfcn.h>
#include <string.h>
int mss_backend_open(struct mss_backend *b) {
    int (*create)(void **, unsigned char);
    memset(b, 0, sizeof(*b));
    b->stage = "fingerprint";
    if (!mfi_backend_library_matches())
        return 0;
    b->stage = "dlopen";
    b->library = dlopen(MFI_BACKEND_LIBRARY, RTLD_NOW | RTLD_LOCAL);
    if (!b->library)
        return 0;
    b->stage = "symbols";
    create = (int (*)(void **, unsigned char))dlsym(b->library, "APSMFiSAP_Create");
    b->exchange = (int (*)(void *, const void *, size_t, unsigned char **, size_t *,
                           unsigned char *))dlsym(b->library, "APSMFiSAP_Exchange");
    b->decrypt =
        (int (*)(void *, const void *, size_t, void *))dlsym(b->library, "APSMFiSAP_Decrypt");
    b->destroy = (void (*)(void *))dlsym(b->library, "APSMFiSAP_Delete");
    if (!create || !b->exchange || !b->decrypt || !b->destroy)
        return 0;
    b->stage = "create";
    b->status = create(&b->sap, MFI_SAP_CREATE_MODE);
    if (b->status || !b->sap)
        return 0;
    b->stage = "ready";
    return 1;
}
void mss_backend_close(struct mss_backend *b) {
    if (b->sap && b->destroy)
        b->destroy(b->sap);
    if (b->library)
        dlclose(b->library);
    memset(b, 0, sizeof(*b));
}
