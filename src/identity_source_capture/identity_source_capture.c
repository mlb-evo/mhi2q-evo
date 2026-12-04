/* Bounded read-only collection of candidate P5092 identity sources. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
/* Fixed allowlist. Binary framing avoids base64/tar/hash utilities on the HU. */
#include <sys/stat.h>

static int identity_capture_file(const char *path, size_t limit) {
    struct stat before, after;
    unsigned char buffer[16384];
    size_t remaining;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return 1; /* Candidate absent or unreadable; try next path. */
    if (fstat(fd, &before) || !S_ISREG(before.st_mode) || before.st_size <= 0 ||
        (uint64_t)before.st_size > limit) {
        close(fd);
        return 1;
    }
    remaining = (size_t)before.st_size;
    printf("BTFILE %s %lu\n", path, (unsigned long)remaining);
    while (remaining) {
        size_t want = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        ssize_t n = read(fd, buffer, want);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0 || fwrite(buffer, 1, (size_t)n, stdout) != (size_t)n) {
            close(fd);
            return 2;
        }
        remaining -= (size_t)n;
    }
    if (fstat(fd, &after) || before.st_size != after.st_size || before.st_mtime != after.st_mtime) {
        close(fd);
        return 2;
    }
    close(fd);
    return putchar('\n') == EOF ? 2 : 0;
}

/* Read-only identity-source audit. The device node is read ONCE, like stock;
 * no whitespace/NUL normalization and no raw serial on the terminal. */
static int identity_capture_sources(void) {
    static const char *configs[] = {
        "/etc/eso/production/dio_manager.json", "/mnt/system/etc/eso/production/dio_manager.json",
        "/etc/eso/presets/dio_manager.json", "/eso/config/dio_manager.json"};
    const char *path = "/dev/nvsku/serial_num";
    struct stat st;
    unsigned char bytes[255];
    ssize_t n;
    size_t i;
    int fd, rc;
    puts("BTFILES_BEGIN");
    for (i = 0; i < sizeof(configs) / sizeof(configs[0]); i++) {
        rc = identity_capture_file(configs[i], 128u * 1024u);
        fprintf(stderr, "identity_source path=%s result=%d\n", configs[i], rc);
        if (rc == 2)
            return 2;
    }
    if (lstat(path, &st)) {
        fprintf(stderr, "identity_source stage=lstat errno=%d\n", errno);
        return 2;
    }
    if (S_ISLNK(st.st_mode)) {
        fputs("identity_source stage=type symlink=1\n", stderr);
        return 2;
    }
    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "identity_source stage=open errno=%d\n", errno);
        return 2;
    }
    do {
        n = read(fd, bytes, sizeof(bytes));
    } while (n < 0 && errno == EINTR);
    if (n <= 0) {
        fprintf(stderr, "identity_source stage=read bytes=%ld errno=%d\n", (long)n,
                n < 0 ? errno : 0);
        close(fd);
        return 2;
    }
    close(fd);
    printf("BTFILE %s %lu\n", path, (unsigned long)n);
    if (fwrite(bytes, 1, (size_t)n, stdout) != (size_t)n || putchar('\n') == EOF)
        return 2;
    puts("BTFILES_END");
    return ferror(stdout) ? 2 : 0;
}

int main(int argc, char **argv) {
    (void)argv;
    if (argc != 1)
        return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    alarm(20);
    return identity_capture_sources();
}
