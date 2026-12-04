/* P5092 stock library fingerprint shared by the isolated MFi helpers. */
#define _POSIX_C_SOURCE 200809L
#include "mfi_backend.h"
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#define MFI_BACKEND_LIBRARY_SIZE 763420
#define MFI_BACKEND_LIBRARY_CRC32 0x697ab927u
int mfi_backend_library_matches(void) {
    struct stat st;
    unsigned char b[4096];
    ssize_t n;
    uint32_t crc = 0xffffffffu;
    unsigned i, j;
    size_t size = 0;
    int fd = open(MFI_BACKEND_LIBRARY, O_RDONLY);
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        if (fd >= 0)
            close(fd);
        return 0;
    }
    while ((n = read(fd, b, sizeof(b))) > 0) {
        size += (size_t)n;
        if (size > MFI_BACKEND_LIBRARY_SIZE) {
            close(fd);
            return 0;
        }
        for (i = 0; i < (unsigned)n; i++) {
            crc ^= b[i];
            for (j = 0; j < 8; j++)
                crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    close(fd);
    return n == 0 && size == MFI_BACKEND_LIBRARY_SIZE &&
           (crc ^ 0xffffffffu) == MFI_BACKEND_LIBRARY_CRC32;
}
int mfi_backend_decode_hex_digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}
