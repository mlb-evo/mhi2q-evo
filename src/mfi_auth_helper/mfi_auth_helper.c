/* Isolated stock MFi API child. Binary output only; no test/random challenge. */
#define _POSIX_C_SOURCE 200809L
#include "../common/mfi/mfi_backend.h"
#include "../common/mfi/mfi_helper_protocol.h"
#include <dlfcn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>
static int write_all(const void *data, size_t n) {
    const unsigned char *p = data;
    while (n) {
        ssize_t k = write(1, p, n);
        if (k <= 0)
            return 0;
        p += k;
        n -= (size_t)k;
    }
    return 1;
}
int main(int argc, char **argv) {
    unsigned char challenge[MFI_AUTH_CHALLENGE_SIZE],
        *data = NULL, header[MFI_HELPER_HEADER_SIZE] = MFI_AUTH_MAGIC;
    size_t n = 0;
    unsigned i;
    int rc;
    void *lib;
    int (*copy)(unsigned char **, size_t *);
    int (*sign)(const unsigned char *, size_t, unsigned char **, size_t *);
    alarm(MFI_HELPER_TIMEOUT_SECONDS);
    umask(077);
    if (argc != 2 ||
        (strcmp(argv[1], "certificate") && strlen(argv[1]) != 2 * MFI_AUTH_CHALLENGE_SIZE))
        return 10;
    if (!mfi_backend_library_matches())
        return 11;
    lib = dlopen(MFI_BACKEND_LIBRARY, RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        return 12;
    copy = (int (*)(unsigned char **, size_t *))dlsym(lib, "APSMFiPlatform_CopyCertificate");
    sign = (int (*)(const unsigned char *, size_t, unsigned char **, size_t *))dlsym(
        lib, "APSMFiPlatform_CreateSignature");
    if (!copy || !sign)
        return 13;
    if (!strcmp(argv[1], "certificate"))
        rc = copy(&data, &n);
    else {
        for (i = 0; i < MFI_AUTH_CHALLENGE_SIZE; i++) {
            int a = mfi_backend_decode_hex_digit(argv[1][2 * i]),
                b = mfi_backend_decode_hex_digit(argv[1][2 * i + 1]);
            if (a < 0 || b < 0)
                return 14;
            challenge[i] = (unsigned char)((a << 4) | b);
        }
        rc = sign(challenge, sizeof(challenge), &data, &n);
    }
    if (rc || !data || !n || n > MFI_AUTH_CERTIFICATE_MAX ||
        (strcmp(argv[1], "certificate") && n > MFI_AUTH_SIGNATURE_MAX)) {
        free(data);
        return 15;
    }
    header[MFI_HELPER_LENGTH_HIGH] = (unsigned char)(n >> 8);
    header[MFI_HELPER_LENGTH_LOW] = (unsigned char)n;
    rc = write_all(header, sizeof(header)) && write_all(data, n);
    free(data);
    return rc ? 0 : 16;
}
