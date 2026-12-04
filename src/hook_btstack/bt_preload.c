/* Preload constructor: validate/arm native event adapter, without a worker. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "../common/async_log.h"
#include "bt_phone_abi.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int bt_phone_events_init(const char *);
static int bt_startup_log_fd = -1;
#ifndef BT_LOADER_LOG
#define BT_LOADER_LOG "/tmp/bt_loader_probe.log"
#endif
__attribute__((destructor)) static void bt_preload_log_shutdown(void) {
    if (bt_startup_log_fd >= 0) {
        cp_log_stop();
        close(bt_startup_log_fd);
        bt_startup_log_fd = -1;
    }
}
static void log_hex(const char *key, const char *value) {
    static const char hex[] = "0123456789abcdef";
    char text[1025];
    size_t i = 0;
    if (!value) {
        cp_log_printf("%s=unset\n", key);
        return;
    }
    for (; value[i] && i < (sizeof(text) - 1) / 2; ++i) {
        text[i * 2] = hex[(unsigned char)value[i] >> 4];
        text[i * 2 + 1] = hex[(unsigned char)value[i] & 15];
    }
    text[i * 2] = 0;
    cp_log_printf("%s=%s\n", key, text);
}
__attribute__((constructor)) static void bt_preload_init(void) {
    const char *token = getenv("BT_LOADER_TOKEN");
    const char *previous = getenv("BT_LOADER_PREVIOUS");
    const char *had = getenv("BT_LOADER_HAD_PRELOAD");
    char saved_token[33], cwd[512];
    int valid = token && strlen(token) == sizeof(saved_token) - 1;
    if (valid) {
        for (unsigned i = 0; i < sizeof(saved_token) - 1; ++i) {
            valid = valid &&
                    ((token[i] >= '0' && token[i] <= '9') || (token[i] >= 'a' && token[i] <= 'f'));
        }
    }
    if (!valid || !previous || !had || (strcmp(had, "0") && strcmp(had, "1"))) {
        return;
    }
    memcpy(saved_token, token, sizeof(saved_token));
    int restored = !strcmp(had, "1") ? setenv("LD_PRELOAD", previous, 1) : unsetenv("LD_PRELOAD");
    unsetenv("BT_LOADER_TOKEN");
    unsetenv("BT_LOADER_PREVIOUS");
    unsetenv("BT_LOADER_HAD_PRELOAD");
    int fd = open(BT_LOADER_LOG, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        return;
    }
    /* QNX setter success may be positive. Start before callback producers. */
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || cp_log_start(fd, "BT")) {
        close(fd);
        return;
    }
    bt_startup_log_fd = fd;
    unsigned bt_match = (uintptr_t)dlsym(RTLD_DEFAULT, "bt") == BT_PHONE_BT;
    unsigned cm_match = (uintptr_t)dlsym(RTLD_DEFAULT, "cmgrContext") == 0x494370u;
    cp_log_printf("constructor_entered=1\nbt_loader_probe=v1\ntoken=%s\npid=%ld\n"
                  "preload_restored=%u\nbt_symbol_match=%u\ncm_symbol_match=%u\n",
                  saved_token, (long)getpid(), restored == 0, bt_match, cm_match);
    log_hex("cwd_hex", getcwd(cwd, sizeof(cwd)) ? cwd : NULL);
    static const char *keys[] = {"IPL_CONFIG_FILE_CONNECTIVITY", "IPL_CONFIG_DIR_CONNECTIVITY",
                                 "IPL_CONFIG_DIR", "IPL_CONFIG_STRATEGY"};
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        log_hex(keys[i], getenv(keys[i]));
    }
    cp_log_puts("complete sdk_calls=0");
    if (!restored && bt_match && cm_match) {
        cp_log_printf("cm_worker_start_rc=%d\n", bt_phone_events_init(saved_token));
    }
}
