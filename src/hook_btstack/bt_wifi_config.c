#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "bt_wifi_config.h"
#include "../common/async_log.h"
#include "../common/utf8.h"
#include "bt_wifi_fingerprint.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void private_clear(void *data, size_t size) {
    volatile unsigned char *p = data;
    while (size--) {
        *p++ = 0;
    }
}
static int field(const unsigned char *data, size_t size, const char *key, const char *name,
                 const unsigned char **value, size_t *value_size,
                 struct bt_wifi_diagnostic *diagnostic) {
    size_t at = 0, length = strlen(key), found = 0;
    diagnostic->field = name;
    diagnostic->reason = "field_missing";
    while (at < size) {
        size_t end = at;
        while (end < size && data[end] != '\n') {
            if (!data[end] || data[end] == '\r') {
                diagnostic->reason = "settings_invalid_text";
                diagnostic->field = "settings";
                return 0;
            }
            ++end;
        }
        if (end - at >= length && !memcmp(data + at, key, length)) {
            if (++found != 1) {
                diagnostic->reason = "field_duplicate";
                return 0;
            }
            *value = data + at + length;
            *value_size = end - at - length;
        }
        at = end + 1;
    }
    return found == 1;
}
static int equal(const unsigned char *data, size_t size, const char *key, const char *name,
                 const char *expected, const char *mismatch,
                 struct bt_wifi_diagnostic *diagnostic) {
    const unsigned char *value;
    size_t n;
    if (!field(data, size, key, name, &value, &n, diagnostic)) {
        return 0;
    }
    /* uaputl PROTOCOL prints a trailing space. Never trim SSID/password. */
    while (n && value[n - 1] == ' ') {
        --n;
    }
    diagnostic->reason = mismatch;
    return n == strlen(expected) && !memcmp(value, expected, n);
}
static int hex(unsigned char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}
int bt_wifi_config_parse(const unsigned char *password, size_t password_size,
                         const unsigned char *settings, size_t settings_size,
                         struct bt_wifi_config *out, struct bt_wifi_diagnostic *diagnostic) {
    struct bt_wifi_config result = {0};
    const unsigned char *ssid, *channel, *key;
    size_t ssid_size, channel_size, key_size, i;
    unsigned char psk[CP_WPA_PSK_BYTES] = {0};
    unsigned difference = 0;
    int ok = 0;
    memset(out, 0, sizeof(*out));
    diagnostic->field = "settings";
    diagnostic->reason = "settings_framing";
    if (!settings || !settings_size || settings_size > BT_WIFI_OUTPUT_BYTES ||
        settings[settings_size - 1] != '\n') {
        goto done;
    }
    diagnostic->field = "password";
    diagnostic->reason = "password_framing";
    if (!password || !password_size || password[password_size - 1] != '\n') {
        goto done;
    }
    --password_size; /* pc's exact "%s\n" output; preserve password spaces. */
    diagnostic->reason = "password_length";
    if (password_size < CP_WPA_PASSWORD_MIN_BYTES || password_size > CP_WPA_PASSWORD_MAX_BYTES) {
        goto done;
    }
    diagnostic->reason = "password_invalid_text";
    for (i = 0; i < password_size; ++i) {
        if (password[i] < ' ' || password[i] > '~') {
            goto done;
        }
    }
    if (!equal(settings, settings_size, "BSS status = ", "bss_status", "started", "ap_not_started",
               diagnostic) ||
        !equal(settings, settings_size, "PROTOCOL = ", "protocol", "WPA2", "unsupported_security",
               diagnostic) ||
        !equal(settings, settings_size, "KeyMgmt = ", "key_management", "PSK",
               "unsupported_security", diagnostic) ||
        !equal(settings, settings_size, "Protocol WPA2 : PairwiseCipher = ", "pairwise_cipher",
               "AES CCMP", "unsupported_security", diagnostic) ||
        !equal(settings, settings_size, "GroupCipher = ", "group_cipher", "AES CCMP",
               "unsupported_security", diagnostic)) {
        goto done;
    }
    if (!field(settings, settings_size, "SSID = ", "ssid", &ssid, &ssid_size, diagnostic)) {
        goto done;
    }
    diagnostic->reason = "ssid_length";
    if (!ssid_size || ssid_size > CP_WPA_SSID_MAX_BYTES) {
        goto done;
    }
    diagnostic->reason = "ssid_invalid_utf8";
    if (!wcp_utf8_valid(ssid, ssid_size)) {
        goto done;
    }
    if (!field(settings, settings_size, "Channel = ", "channel", &channel, &channel_size,
               diagnostic)) {
        goto done;
    }
    diagnostic->reason = "channel_format";
    if (!channel_size || channel_size > 3) {
        goto done;
    }
    for (i = 0; i < channel_size; ++i) {
        if (channel[i] < '0' || channel[i] > '9') {
            goto done;
        }
        result.channel = result.channel * 10 + channel[i] - '0';
    }
    diagnostic->reason = "channel_range";
    if (!result.channel || result.channel > BT_WIFI_CHANNEL_MAX) {
        goto done;
    }
    if (!field(settings, settings_size, "WPA passphrase = ", "driver_psk", &key, &key_size,
               diagnostic)) {
        goto done;
    }
    diagnostic->reason = "psk_format";
    if (key_size != 2 * CP_WPA_PSK_BYTES) {
        goto done;
    }
    for (i = 0; i < key_size; ++i) {
        if (hex(key[i]) < 0) {
            goto done;
        }
    }
    diagnostic->reason = "psk_derivation_failed";
    if (!cp_wpa_psk(password, password_size, ssid, ssid_size, psk)) {
        goto done;
    }
    for (i = 0; i < sizeof(psk); ++i) {
        difference |= psk[i] ^ (unsigned char)((hex(key[2 * i]) << 4) | hex(key[2 * i + 1]));
    }
    diagnostic->reason = "psk_mismatch";
    if (difference) {
        goto done;
    }
    memcpy(result.ssid, ssid, ssid_size);
    memcpy(result.password, password, password_size);
    result.ssid_size = ssid_size;
    result.password_size = password_size;
    *out = result;
    diagnostic->reason = "ok";
    diagnostic->field = "none";
    ok = 1;
done:
    private_clear(psk, sizeof(psk));
    private_clear(&result, sizeof(result));
    return ok;
}
static uint64_t now_ms(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) {
        return 0;
    }
    return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}
static int fingerprint(const char *path, size_t expected_size, uint32_t expected_crc,
                       const char **operation) {
    unsigned char bytes[4096];
    struct stat st;
    uint32_t crc = UINT32_MAX;
    size_t total = 0, i;
    unsigned bit;
    int fd, ok = 0, saved;
    *operation = "open";
    fd = open(path, O_RDONLY | O_NONBLOCK);
    ssize_t n;
    if (fd < 0) {
        return 0;
    }
    *operation = "cloexec";
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        goto done;
    }
    *operation = "fstat";
    if (fstat(fd, &st)) {
        goto done;
    }
    *operation = "file_type";
    if (!S_ISREG(st.st_mode)) {
        errno = EINVAL;
        goto done;
    }
    *operation = "file_size";
    if (st.st_size != (off_t)expected_size) {
        errno = EINVAL;
        goto done;
    }
    *operation = "read";
    for (;;) {
        n = read(fd, bytes, sizeof(bytes));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            break;
        }
        total += (size_t)n;
        if (total > expected_size) {
            *operation = "file_size_changed";
            errno = EINVAL;
            goto done;
        }
        for (i = 0; i < (size_t)n; ++i) {
            crc ^= bytes[i];
            for (bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0u - (crc & 1u)));
            }
        }
    }
    if (n == 0) {
        *operation = total == expected_size ? "crc" : "file_size_changed";
    }
    ok = n == 0 && total == expected_size && (crc ^ UINT32_MAX) == expected_crc;
    if (!ok && n >= 0) {
        errno = EINVAL;
    }
done:
    saved = errno;
    close(fd);
    errno = saved;
    return ok;
}
/* Child output stays in bounded private memory. Neither stream goes to logs. */
static int query(const char *path, char *const args[], unsigned timeout_ms, unsigned char *out,
                 size_t capacity, size_t *used, const char *stage) {
    extern char **environ;
    char *environment[129];
    size_t entries = 0, bytes = 0, i;
    int saved, exit_code = -1, term_signal = 0;
    const char *operation = "clock";
    int pipefd[2] = {-1, -1}, nullfd = -1, status = 0, ok = 0, exited = 0, eof = 0;
    pid_t pid = -1;
    uint64_t start = now_ms();
    *used = 0;
    cp_log_printf("wireless_wifi_query stage=%s utility=%s status=begin\n", stage, path);
    if (!start) {
        if (!errno) {
            errno = EIO;
        }
        goto done;
    }
    operation = "environment";
    for (i = 0; environ[i]; ++i) {
        if (!strncmp(environ[i], "LD_PRELOAD=", 11) || !strncmp(environ[i], "BT_LOADER_", 10) ||
            !strncmp(environ[i],
                     "IPL_CONFIG_FILE_FRAMEWORK=", sizeof("IPL_CONFIG_FILE_FRAMEWORK=") - 1)) {
            continue;
        }
        bytes += strlen(environ[i]) + 1;
        if (entries == 128 || bytes > 16384) {
            errno = E2BIG;
            goto done;
        }
        environment[entries++] = environ[i];
    }
    environment[entries] = NULL;
    operation = "pipe";
    if (pipe(pipefd)) {
        goto done;
    }
    operation = "pipe_flags";
    for (i = 0; i < 2; ++i) {
        if (pipefd[i] < 3) {
            operation = "pipe_dup";
            int moved = fcntl(pipefd[i], F_DUPFD, 3);
            close(pipefd[i]);
            pipefd[i] = moved;
            if (moved < 0) {
                goto done;
            }
        }
        operation = "pipe_cloexec";
        if (fcntl(pipefd[i], F_SETFD, FD_CLOEXEC) < 0) {
            goto done;
        }
    }
    operation = "pipe_getfl";
    int flags = fcntl(pipefd[0], F_GETFL, 0);
    if (flags < 0) {
        goto done;
    }
    operation = "pipe_nonblock";
    if (fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK) < 0) {
        goto done;
    }
    operation = "null_open";
    nullfd = open("/dev/null", O_RDWR);
    if (nullfd >= 0 && nullfd < 3) {
        operation = "null_dup";
        int moved = fcntl(nullfd, F_DUPFD, 3);
        close(nullfd);
        nullfd = moved;
    }
    if (nullfd < 0) {
        goto done;
    }
    operation = "null_cloexec";
    if (fcntl(nullfd, F_SETFD, FD_CLOEXEC) < 0) {
        goto done;
    }
    operation = "spawn";
#ifdef __QNXNTO__
    {
        const int map[3] = {nullfd, pipefd[1], nullfd};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        pid = spawn(path, 3, map, &inherit, args, environment);
    }
#else
    {
        posix_spawn_file_actions_t actions;
        int rc = posix_spawn_file_actions_init(&actions);
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&actions, nullfd, STDIN_FILENO);
            if (!rc) {
                rc = posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
            }
            if (!rc) {
                rc = posix_spawn_file_actions_adddup2(&actions, nullfd, STDERR_FILENO);
            }
            if (!rc) {
                rc = posix_spawn(&pid, path, &actions, NULL, args, environment);
            }
            posix_spawn_file_actions_destroy(&actions);
        }
        if (rc) {
            errno = rc;
            pid = -1;
        }
    }
#endif
    close(pipefd[1]);
    pipefd[1] = -1;
    if (pid <= 0) {
        goto done;
    }
    while (!exited || !eof) {
        uint64_t now = now_ms();
        if (!now || now < start || now - start >= timeout_ms) {
            operation = !now || now < start ? "clock" : "timeout";
            errno = !now || now < start ? EIO : ETIMEDOUT;
            goto done;
        }
        operation = "read";
        ssize_t n = read(pipefd[0], out + *used, capacity - *used);
        if (n > 0) {
            *used += (size_t)n;
            if (*used == capacity) {
                operation = "output_limit";
                errno = EFBIG;
                goto done;
            }
        } else if (!n) {
            eof = 1;
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            goto done;
        }
        if (!exited) {
            operation = "waitpid";
            pid_t got = waitpid(pid, &status, WNOHANG);
            if (got == pid) {
                exited = 1;
            } else if (got < 0 && errno != EINTR) {
                goto done;
            }
        }
        if (exited && (!WIFEXITED(status) || WEXITSTATUS(status))) {
            operation = "child_status";
            errno = ECHILD;
            goto done;
        }
        if (!eof || !exited) {
            if (eof) {
                struct timespec delay = {0, BT_WIFI_CHILD_POLL_MS * 1000000};
                nanosleep(&delay, NULL);
            } else {
                struct pollfd pollfd = {pipefd[0], POLLIN, 0};
                poll(&pollfd, 1, BT_WIFI_CHILD_POLL_MS);
            }
        }
    }
    operation = *used ? "complete" : "empty_output";
    ok = *used != 0;
    if (!ok) {
        errno = EIO;
    }
done:
    saved = errno;
    if (pid > 0 && !exited) {
        kill(pid, SIGKILL);
        pid_t got;
        do {
            got = waitpid(pid, &status, 0);
        } while (got < 0 && errno == EINTR);
        exited = got == pid;
    }
    if (pipefd[0] >= 0) {
        close(pipefd[0]);
    }
    if (pipefd[1] >= 0) {
        close(pipefd[1]);
    }
    if (nullfd >= 0) {
        close(nullfd);
    }
    if (!ok) {
        memset(out, 0, capacity);
    }
    if (exited) {
        if (WIFEXITED(status)) {
            exit_code = WEXITSTATUS(status);
        }
        if (WIFSIGNALED(status)) {
            term_signal = WTERMSIG(status);
        }
    }
    uint64_t end = now_ms();
    cp_log_printf("wireless_wifi_query stage=%s utility=%s status=%s operation=%s errno=%d "
                  "stdout_bytes=%lu duration_ms=%llu exit_code=%d signal=%d reaped=%d\n",
                  stage, path, ok ? "ready" : "failed", operation, ok ? 0 : saved,
                  (unsigned long)*used,
                  (unsigned long long)(start && end >= start ? end - start : 0), exit_code,
                  term_signal, exited);
    errno = saved;
    return ok;
}
int bt_wifi_config_read(struct bt_wifi_config *out) {
    unsigned char settings[BT_WIFI_OUTPUT_BYTES], password[CP_WPA_PASSWORD_MAX_BYTES + 2];
    unsigned char again[CP_WPA_PASSWORD_MAX_BYTES + 2];
    size_t settings_size = 0, password_size = 0, again_size = 0;
    char *pc[] = {(char *)BT_WIFI_PC, (char *)BT_WIFI_PASSWORD_QUERY, NULL};
    char *uap[] = {(char *)BT_WIFI_UAPUTL, (char *)"sys_config", NULL};
    const char *stage = "fingerprint", *utility = BT_WIFI_PC, *operation = "none";
    struct bt_wifi_diagnostic diagnostic = {"reader_failed", "none"};
    int ok = 0;
    memset(out, 0, sizeof(*out));
    cp_log_printf("wireless_wifi stage=fingerprint status=begin utility=%s\n", utility);
    if (!fingerprint(BT_WIFI_PC, BT_WIFI_PC_BYTES, BT_WIFI_PC_CRC32, &operation)) {
        goto done;
    }
    utility = BT_WIFI_UAPUTL;
    cp_log_printf("wireless_wifi stage=fingerprint status=begin utility=%s\n", utility);
    if (!fingerprint(BT_WIFI_UAPUTL, BT_WIFI_UAP_BYTES, BT_WIFI_UAP_CRC32, &operation)) {
        goto done;
    }
    stage = "password_read";
    utility = BT_WIFI_PC;
    operation = "query";
    if (!query(BT_WIFI_PC, pc, BT_WIFI_PC_TIMEOUT_MS, password, sizeof(password), &password_size,
               stage)) {
        goto done;
    }
    stage = "ap_read";
    utility = BT_WIFI_UAPUTL;
    if (!query(BT_WIFI_UAPUTL, uap, BT_WIFI_UAP_TIMEOUT_MS, settings, sizeof(settings),
               &settings_size, stage)) {
        goto done;
    }
    stage = "password_recheck";
    utility = BT_WIFI_PC;
    if (!query(BT_WIFI_PC, pc, BT_WIFI_PC_TIMEOUT_MS, again, sizeof(again), &again_size, stage)) {
        goto done;
    }
    stage = "snapshot_validation";
    utility = "none";
    operation = "compare_password";
    diagnostic.reason = "password_changed";
    diagnostic.field = "password";
    errno = EINVAL;
    if (password_size != again_size || memcmp(password, again, password_size)) {
        goto done;
    }
    operation = "parse_snapshot";
    if (!bt_wifi_config_parse(password, password_size, settings, settings_size, out, &diagnostic)) {
        goto done;
    }
    ok = 1;
done:
    cp_log_printf("wireless_wifi stage=%s status=%s utility=%s operation=%s reason=%s field=%s "
                  "errno=%d source=" BT_WIFI_SOURCE "\n",
                  stage, ok ? "ready" : "failed", utility, operation, diagnostic.reason,
                  diagnostic.field, ok ? 0 : errno);
    private_clear(settings, sizeof(settings));
    private_clear(password, sizeof(password));
    private_clear(again, sizeof(again));
    return ok;
}
