/* Isolated one-shot stock network MFi SAP. Same pinned library gate as the
 * validated BT signing helper. No private-key export or persistent SAP state. */
#define _POSIX_C_SOURCE 200809L
#include "../common/mfi/mfi_backend.h"
#include "../common/mfi/mfi_helper_protocol.h"
#include <dlfcn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
static int output(const unsigned char *p, size_t n) {
    while (n) {
        ssize_t k = write(1, p, n);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            return 0;
        p += k;
        n -= (size_t)k;
    }
    return 1;
}
int main(int argc, char **argv) {
    unsigned char input[MFI_SAP_REQUEST_SIZE], *bytes = NULL, done = 0,
                                               header[MFI_HELPER_HEADER_SIZE] = MFI_SAP_MAGIC;
    size_t n = 0;
    unsigned i;
    void *lib, *sap = NULL;
    int rc;
    int (*create)(void **, unsigned char);
    int (*exchange)(void *, const void *, size_t, unsigned char **, size_t *, unsigned char *);
    void (*destroy)(void *);
    alarm(MFI_HELPER_TIMEOUT_SECONDS);
    umask(077);
    if (argc != 2 || strlen(argv[1]) != 2 * MFI_SAP_REQUEST_SIZE)
        return 10;
    for (i = 0; i < MFI_SAP_REQUEST_SIZE; i++) {
        int a = mfi_backend_decode_hex_digit(argv[1][2 * i]),
            b = mfi_backend_decode_hex_digit(argv[1][2 * i + 1]);
        if (a < 0 || b < 0)
            return 10;
        input[i] = (unsigned char)((a << 4) | b);
    }
    if (input[0] != MFI_SAP_REQUEST_PREFIX || !mfi_backend_library_matches())
        return 11;
    lib = dlopen(MFI_BACKEND_LIBRARY, RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        return 12;
    create = (int (*)(void **, unsigned char))dlsym(lib, "APSMFiSAP_Create");
    exchange = (int (*)(void *, const void *, size_t, unsigned char **, size_t *,
                        unsigned char *))dlsym(lib, "APSMFiSAP_Exchange");
    destroy = (void (*)(void *))dlsym(lib, "APSMFiSAP_Delete");
    if (!create || !exchange || !destroy)
        return 13;
    rc = create(&sap, MFI_SAP_CREATE_MODE);
    if (rc || !sap)
        return 14;
    rc = exchange(sap, input, sizeof(input), &bytes, &n, &done);
    destroy(sap);
    if (rc || !done || !bytes || n < MFI_SAP_RESPONSE_MIN || n > MFI_SAP_RESPONSE_MAX) {
        free(bytes);
        return 15;
    }
    header[MFI_HELPER_LENGTH_HIGH] = (unsigned char)(n >> 8);
    header[MFI_HELPER_LENGTH_LOW] = (unsigned char)n;
    rc = output(header, sizeof(header)) && output(bytes, n);
    free(bytes);
    return rc ? 0 : 16;
}
