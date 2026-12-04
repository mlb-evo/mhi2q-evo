/* Project-owned same-PID launcher for the native SI process. No radio/SDK calls. */
#define _POSIX_C_SOURCE 200809L
#include "../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef SI_LOADER_ORIGINAL
#define SI_LOADER_ORIGINAL "/mnt/app/root/hooks/smartphone_integrator.stock"
#endif
#ifndef SI_LOADER_HOST
#define SI_LOADER_HOST "/mnt/app/root/hooks/smartphone_integrator.hook-host"
#endif
#ifndef SI_LOADER_LIBRARY
#define SI_LOADER_LIBRARY "/mnt/app/root/hooks/libsi_wireless.so"
#endif
#ifndef SI_LOADER_ENABLE
#define SI_LOADER_ENABLE "/mnt/app/root/hooks/si_wireless.enabled"
#endif
#ifndef SI_LOADER_LOG
#define SI_LOADER_LOG "/tmp/carplay-si-loader.log"
#endif
static const char enable_contents[] = "p5092-native-wireless-v1\n";
enum {
    SI_LOADER_PRELOAD_MAX_BYTES = 4096,
    SI_LOADER_CHECKSUM_BUFFER_BYTES = 8192,
    SI_LOADER_CRC_BITS = 8
};
#define SI_LOADER_CRC_TOP UINT32_C(0x80000000)
#define SI_LOADER_CRC_POLYNOMIAL UINT32_C(0x04c11db7)
static uint32_t crc_byte(uint32_t crc, unsigned byte) {
    unsigned i;
    crc ^= (uint32_t)byte << 24;
    for (i = 0; i < SI_LOADER_CRC_BITS; i++)
        crc = crc & SI_LOADER_CRC_TOP ? (crc << 1) ^ SI_LOADER_CRC_POLYNOMIAL : crc << 1;
    return crc;
}
static int regular(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISREG(st.st_mode);
}
/* Non-log data output, matching POSIX cksum. HU shell has no cksum command. */
static int checksum(const char *path) {
    unsigned char bytes[SI_LOADER_CHECKSUM_BUFFER_BYTES];
    FILE *file;
    uint64_t size = 0, length;
    uint32_t crc = 0;
    size_t count, i;
    int bad;
    if (!regular(path) || !(file = fopen(path, "rb")))
        return EXIT_FAILURE;
    while ((count = fread(bytes, 1, sizeof(bytes), file))) {
        size += count;
        for (i = 0; i < count; i++)
            crc = crc_byte(crc, bytes[i]);
    }
    bad = ferror(file);
    fclose(file);
    if (bad)
        return EXIT_FAILURE;
    for (length = size; length; length >>= SI_LOADER_CRC_BITS)
        crc = crc_byte(crc, (unsigned)(length & 255));
    return fprintf(stdout, "%u %llu\n", (unsigned)~crc, (unsigned long long)size) < 0
               ? EXIT_FAILURE
               : EXIT_SUCCESS;
}
static int enabled(void) {
    char bytes[sizeof(enable_contents)];
    int fd;
    ssize_t count;
    size_t used = 0;
    if (!regular(SI_LOADER_ENABLE) || !regular(SI_LOADER_LIBRARY) ||
        (fd = open(SI_LOADER_ENABLE, O_RDONLY | O_NONBLOCK)) < 0)
        return 0;
    while (used < sizeof(bytes)) {
        count = read(fd, bytes + used, sizeof(bytes) - used);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        used += (size_t)count;
    }
    close(fd);
    return used == sizeof(enable_contents) - 1 &&
           !memcmp(bytes, enable_contents, sizeof(enable_contents) - 1);
}
int main(int argc, char **argv) {
    char preload[SI_LOADER_PRELOAD_MAX_BYTES], prior_preload[SI_LOADER_PRELOAD_MAX_BYTES];
    const char *previous;
    const char *executable = SI_LOADER_ORIGINAL;
    int fd, error;
    unsigned logger = 0, prepared = 0, had_previous = 0;
    if (argc == 3 && !strcmp(argv[1], "--cksum"))
        return checksum(argv[2]);
    fd = regular(SI_LOADER_LOG) || access(SI_LOADER_LOG, F_OK) != 0
             ? open(SI_LOADER_LOG, O_WRONLY | O_CREAT | O_APPEND, 0600)
             : -1;
    if (fd >= 0) {
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        logger = cp_log_start(fd, "si-loader") == 0;
    }
    if (!regular(SI_LOADER_ORIGINAL) || access(SI_LOADER_ORIGINAL, X_OK)) {
        cp_log_printf("[si-loader] stock unavailable errno=%d\n", errno);
        goto failed;
    }
    previous = getenv("LD_PRELOAD");
    had_previous = previous != NULL;
    if (enabled() && regular(SI_LOADER_HOST) && !access(SI_LOADER_HOST, X_OK)) {
        if (snprintf(preload, sizeof(preload), "%s%s%s", SI_LOADER_LIBRARY,
                     previous && *previous ? ":" : "",
                     previous ? previous : "") >= (int)sizeof(preload) ||
            snprintf(prior_preload, sizeof(prior_preload), "%s", previous ? previous : "") >=
                (int)sizeof(prior_preload) ||
            setenv("LD_PRELOAD", preload, 1)) {
            cp_log_printf("[si-loader] preserving stock environment errno=%d\n", errno);
        } else {
            executable = SI_LOADER_HOST;
            prepared = 1;
            cp_log_puts("[si-loader] executing prepared SI with native wireless hook\n");
        }
    } else {
        cp_log_puts("[si-loader] executing stock SI without native wireless enable\n");
    }
    /* Drain before exec: no logger worker, extra process or app-partition writes
     * survive this launcher. The stock process keeps the tracked PID/argv. */
    if (logger)
        cp_log_stop();
    if (fd >= 0)
        close(fd);
    execv(executable, argv);
    error = errno;
    fd = open(SI_LOADER_LOG, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd >= 0 && cp_log_start(fd, "si-loader") == 0) {
        cp_log_printf("[si-loader] exec failed errno=%d\n", error);
        cp_log_stop();
    }
    if (fd >= 0)
        close(fd);
    if (prepared) {
        /* If QNX refuses the prepared ELF itself, restore the caller's preload
         * before same-PID stock exec; do not create a service restart loop. */
        if (had_previous ? setenv("LD_PRELOAD", prior_preload, 1) : unsetenv("LD_PRELOAD"))
            return EXIT_FAILURE;
        execv(SI_LOADER_ORIGINAL, argv);
    }
    return EXIT_FAILURE;
failed:
    if (logger)
        cp_log_stop();
    if (fd >= 0)
        close(fd);
    return EXIT_FAILURE;
}
