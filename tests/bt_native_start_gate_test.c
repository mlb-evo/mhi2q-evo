/* Unified readiness is covered by bt_unified_start_gate_test.c.
 * Retain actual on-disk metadata input validation independently. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "bt_runtime_tick_under_test.h"
int main(int argc, char **argv) {
    char path[512], alias[512];
    unsigned char bytes[8];
    size_t used;
    assert(argc == 2);
    assert(snprintf(path, sizeof(path), "%s/metadata", argv[1]) > 0);
    assert(snprintf(alias, sizeof(alias), "%s/alias", argv[1]) > 0);
    assert(!bt_wireless_runtime_read_small(path, bytes, sizeof(bytes), &used));
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "phone", 5) == 5 && !close(fd));
    assert(bt_wireless_runtime_read_small(path, bytes, sizeof(bytes), &used));
    assert(used == 5 && !memcmp(bytes, "phone", 5));
    assert(!bt_wireless_runtime_read_small(path, bytes, 4, &used));
    assert(!symlink(path, alias));
    assert(!bt_wireless_runtime_read_small(alias, bytes, sizeof(bytes), &used));
    assert(!bt_wireless_runtime_read_small(argv[1], bytes, sizeof(bytes), &used));
    assert(!unlink(alias) && !unlink(path));
    return 0;
}
