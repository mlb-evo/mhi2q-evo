#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int setters, fail_setter;
static int wifi_fcntl(int fd, int command, ...) {
    int value, result;
    va_list args;
    if (command == F_GETFL || command == F_GETFD) {
        return fcntl(fd, command);
    }
    va_start(args, command);
    value = va_arg(args, int);
    va_end(args);
    if (fail_setter && (command == F_SETFL || command == F_SETFD)) {
        errno = EIO;
        return -1;
    }
    result = fcntl(fd, command, value);
    if (command == F_SETFL || command == F_SETFD) {
        ++setters;
        return result < 0 ? result : 7;
    }
    return result;
}
#define fcntl wifi_fcntl
#include "../src/hook_btstack/bt_wifi_config.c"
#undef fcntl
#include "bt_wifi_snapshot_fixture.h"
static int change_password, fail_fingerprint, fail_ap;
static int fixture_fingerprint(const char *path, size_t size, uint32_t crc,
                               const char **operation) {
    (void)size;
    (void)crc;
    *operation = "crc";
    if ((fail_fingerprint == 1 && !strcmp(path, BT_WIFI_PC)) ||
        (fail_fingerprint == 2 && !strcmp(path, BT_WIFI_UAPUTL))) {
        errno = EINVAL;
        return 0;
    }
    return 1;
}
static int fixture_query(const char *path, char *const args[], unsigned timeout_ms,
                         unsigned char *out, size_t capacity, size_t *used, const char *stage) {
    const unsigned char *data = fixture_settings;
    size_t size = sizeof(fixture_settings);
    assert(timeout_ms && args[0] && args[1] && !args[2]);
    if (!strcmp(path, BT_WIFI_PC)) {
        assert(!strcmp(args[1], BT_WIFI_PASSWORD_QUERY));
        data = (const unsigned char *)(change_password && !strcmp(stage, "password_recheck")
                                           ? "87654321\n"
                                           : "12345678\n");
        size = strlen((const char *)data);
    } else {
        assert(!strcmp(path, BT_WIFI_UAPUTL) && !strcmp(args[1], "sys_config"));
        if (fail_ap) {
            errno = ETIMEDOUT;
            return 0;
        }
    }
    assert(size < capacity);
    memcpy(out, data, size);
    *used = size;
    return 1;
}
#define fingerprint fixture_fingerprint
#define query fixture_query
#define bt_wifi_config_read fixture_read
#include "bt_wifi_read_under_test.h"
#undef bt_wifi_config_read
#undef query
#undef fingerprint
int main(int argc, char **argv) {
    unsigned char output[64];
    size_t used;
    if (argc == 2) {
        if (!strcmp(argv[1], "good")) {
            assert(!getenv("LD_PRELOAD") && !getenv("BT_LOADER_FAKE") &&
                   !getenv("IPL_CONFIG_FILE_FRAMEWORK"));
            assert(write(STDERR_FILENO, "not-for-logs", 12) == 12);
            assert(write(STDOUT_FILENO, "12345678\n", 9) == 9);
            return 0;
        }
        if (!strcmp(argv[1], "overflow")) {
            unsigned char data[1024] = {0};
            (void)write(STDOUT_FILENO, data, sizeof(data));
            return 0;
        }
        if (!strcmp(argv[1], "hang")) {
            close(STDOUT_FILENO);
            sleep(3);
            return 0;
        }
        if (!strcmp(argv[1], "signal")) {
            raise(SIGTERM);
            return 1;
        }
        if (!strcmp(argv[1], "fail")) {
            (void)write(STDOUT_FILENO, "misleading-output\n", 18);
            return 1;
        }
        return 0;
    }
    char log_path[] = "/private/tmp/wifi-query-log-XXXXXX", log[32768];
    int logfd = mkstemp(log_path);
    assert(logfd >= 0 && !unlink(log_path));
    assert(fcntl(logfd, F_SETFD, FD_CLOEXEC) >= 0);
    assert(!cp_log_start(logfd, "WIFI_TEST"));
    char *args[] = {argv[0], "good", NULL};
    assert(!setenv("BT_LOADER_FAKE", "private", 1));
    assert(!setenv("IPL_CONFIG_FILE_FRAMEWORK", "/tmp/unexpected.json", 1));
    assert(query(argv[0], args, 2000, output, sizeof(output), &used, "fixture"));
    assert(used == 9 && !memcmp(output, "12345678\n", used));
    assert(setters > 0);
    assert(getenv("BT_LOADER_FAKE") && getenv("IPL_CONFIG_FILE_FRAMEWORK"));
    args[1] = "overflow";
    assert(!query(argv[0], args, 2000, output, sizeof(output), &used, "fixture") && errno == EFBIG);
    for (size_t i = 0; i < sizeof(output); ++i) {
        assert(!output[i]);
    }
    args[1] = "hang";
    uint64_t start = now_ms();
    assert(!query(argv[0], args, 100, output, sizeof(output), &used, "fixture") &&
           errno == ETIMEDOUT);
    assert(now_ms() - start < 1500);
    args[1] = "fail";
    assert(!query(argv[0], args, 2000, output, sizeof(output), &used, "fixture") &&
           errno == ECHILD);
    args[1] = "signal";
    assert(!query(argv[0], args, 2000, output, sizeof(output), &used, "fixture") &&
           errno == ECHILD);
    args[1] = "empty";
    assert(!query(argv[0], args, 2000, output, sizeof(output), &used, "fixture"));
    args[1] = "good";
    fail_setter = 1;
    assert(!query(argv[0], args, 2000, output, sizeof(output), &used, "fixture"));
    fail_setter = 0;
    /* Closed standard descriptors must not make CLOEXEC consume the child's stdin. */
    int original = fcntl(STDIN_FILENO, F_DUPFD, 3);
    assert(original >= 0 && !close(STDIN_FILENO));
    assert(query(argv[0], args, 2000, output, sizeof(output), &used, "fixture"));
    assert(dup2(original, STDIN_FILENO) == STDIN_FILENO);
    close(original);
    const char *operation;
    assert(!fingerprint(argv[0], 1, 0, &operation));
    assert(!strcmp(operation, "file_size"));
    struct bt_wifi_config snapshot;
    assert(!bt_wifi_config_read(&snapshot)); /* Stock utility is absent on this host. */
    fail_fingerprint = 1;
    assert(!fixture_read(&snapshot));
    fail_fingerprint = 2;
    assert(!fixture_read(&snapshot));
    fail_fingerprint = 0;
    change_password = 1;
    assert(!fixture_read(&snapshot));
    change_password = 0;
    fail_ap = 1;
    assert(!fixture_read(&snapshot));
    fail_ap = 0;
    assert(fixture_read(&snapshot));
    cp_log_stop();
    assert(lseek(logfd, 0, SEEK_SET) == 0);
    ssize_t count = read(logfd, log, sizeof(log) - 1);
    assert(count > 0);
    log[count] = 0;
    assert(strstr(log, "operation=output_limit"));
    assert(strstr(log, "operation=timeout"));
    assert(strstr(log, "exit_code=1 signal=0 reaped=1"));
    assert(strstr(log, "exit_code=-1 signal=15 reaped=1"));
    assert(strstr(log, "exit_code=-1 signal=9 reaped=1"));
    assert(strstr(log, "operation=empty_output"));
    assert(strstr(log, "utility=" BT_WIFI_PC " operation=open"));
    assert(strstr(log, "stdout_bytes=9 duration_ms="));
    assert(strstr(log, "utility=" BT_WIFI_PC " operation=crc"));
    assert(strstr(log, "utility=" BT_WIFI_UAPUTL " operation=crc"));
    assert(strstr(log, "operation=compare_password reason=password_changed field=password"));
    assert(strstr(log, "stage=ap_read status=failed utility=" BT_WIFI_UAPUTL));
    assert(strstr(log, "operation=parse_snapshot reason=ok field=none"));
    assert(!strstr(log, "Test AP") && !strstr(log, "87654321") && !strstr(log, fixture_psk_hex));
    assert(!strstr(log, "12345678") && !strstr(log, "not-for-logs") &&
           !strstr(log, "misleading-output"));
    close(logfd);
    return 0;
}
