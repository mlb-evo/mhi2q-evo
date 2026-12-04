#define _POSIX_C_SOURCE 200809L
#include "../src/hook_btstack/bt_phone_abi.h"
#include "../src/hook_btstack/bt_phone_lifecycle.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static struct bt_phone_lifecycle phones;
static struct bt_phone_task *running_task;
static pthread_mutex_t test_sdk = PTHREAD_MUTEX_INITIALIZER;
static char session_token[33];
enum { BT_PHONE_OPEN_RETRY_MS = 1000 };
static uint64_t clock_ms;
static unsigned begins, queries, reports, cancels, finishes, retired, retryable, disconnect_wait;
static unsigned char address[] = {1, 2, 3, 4, 5, 6};
static uint64_t now_ms(void) {
    return clock_ms;
}
static int bt_cm_session_current(void) {
    return bt_phone_current(running_task);
}
static int worker_open(const char *path, int flags) {
    assert(strstr(path, "/as") && flags == O_RDONLY);
    return 42;
}
static int worker_fcntl(int fd, int command, int flags) {
    assert(fd == 42 && command == F_SETFD && flags == FD_CLOEXEC);
    return 1; /* Real descriptor setup is covered separately; positive QNX success. */
}
static ssize_t worker_pread(int fd, void *data, size_t size, off_t offset) {
    assert(fd == 42 && size == sizeof(uint32_t) && offset == BT_PHONE_SDK_MUTEX);
    uint32_t pointer = 4;
    memcpy(data, &pointer, size);
    return (ssize_t)size;
}
static int worker_close(int fd) {
    assert(fd == 42);
    return 0;
}
static int worker_sleep(const struct timespec *delay, struct timespec *remaining) {
    (void)remaining;
    clock_ms += (uint64_t)delay->tv_sec * 1000 + (unsigned)delay->tv_nsec / 1000000;
    if (disconnect_wait) {
        disconnect_wait = 0;
        bt_phone_disconnected(&phones, address);
    }
    return 0;
}
static uint32_t find_remote(int fd, const unsigned char *peer) {
    assert(fd == 42 && !memcmp(peer, address, sizeof(address)));
    return 0x1000;
}
static int bt_rfcomm_begin_generation(uint64_t generation) {
    assert(generation && begins == finishes); /* Previous helper owner already cleaned up. */
    ++begins;
    return 1;
}
static int bt_sdp_begin_generation(uint64_t generation) {
    assert(generation);
    return 1;
}
static int bt_auth_prepare(void) {
    return 1;
}
static int bt_wireless_prepare(const char *token) {
    assert(token == session_token);
    return 1;
}
static const char *bt_wireless_error(void) {
    return "fixture";
}
static int bt_sdp_submit_remote(int fd, uint32_t remote) {
    assert(fd == 42 && remote == 0x1000 && queries < begins);
    ++queries;
    return 1;
}
static const char *bt_sdp_wait_reason(void) {
    return "fixture";
}
static void bt_sdp_report(FILE *out) {
    assert(!out);
    ++reports;
}
static void bt_rfcomm_report(FILE *out) {
    assert(!out);
}
static int bt_rfcomm_retryable_open(void) {
    return retryable;
}
static void bt_sdp_retire(void) {
    ++retired;
}
static void bt_rfcomm_cancel_generation(void) {
    ++cancels;
}
static void bt_rfcomm_finish_generation(void) {
    ++finishes;
}
#define open worker_open
#define fcntl worker_fcntl
#define pread worker_pread
#define close worker_close
#define nanosleep worker_sleep
#include "worker.h"
#undef open
#undef fcntl
#undef pread
#undef close
#undef nanosleep
static int spawn(void *context, struct bt_phone_task *task) {
    (void)context;
    assert(task && finishes == begins); /* No overlap between workers. */
    return 0;
}
static void run_test(unsigned failed_opens, unsigned disconnect) {
    begins = queries = reports = cancels = finishes = retired = 0;
    clock_ms = 1;
    assert(bt_phone_lifecycle_init(&phones, spawn, NULL));
    assert(bt_phone_connected(&phones, address));
    while (phones.active) {
        retryable = begins < failed_opens;
        disconnect_wait = disconnect;
        run_connection(phones.active);
        assert(!running_task && queries == begins && reports == begins && cancels == begins &&
               retired == begins && finishes == begins);
    }
    unsigned expected = disconnect ? 1 : failed_opens < 3 ? failed_opens + 1 : 3;
    assert(begins == expected);
    assert(bt_phone_lifecycle_dispose(&phones));
}
int main(void) {
    int log_fd = open("/dev/null", O_WRONLY);
    assert(log_fd >= 0 && !cp_log_start(log_fd, "phone-worker-test"));
    run_test(0, 0); /* Admitted RFCOMM session never retries. */
    run_test(1, 0); /* Rejection recovers with fresh generation/SDP. */
    run_test(9, 0); /* Permanent rejection exhausts the budget. */
    run_test(9, 1); /* Disconnect during backoff cancels the retry. */
    cp_log_stop();
    close(log_fd);
    return 0;
}
