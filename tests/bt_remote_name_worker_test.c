#include "../src/hook_btstack/bt_remote_name.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
static uint64_t now = 100;
static unsigned submits, synchronous, rc = BRN_SUBMIT_PENDING;
static unsigned char borrowed[BRN_NAME_MAX_BYTES];
static uint64_t bt_rfcomm_now_ms(void) {
    return now;
}
static int bt_wireless_runtime_peer_read(void *unused, uint32_t address, void *out, size_t n) {
    (void)unused;
    assert(address == 0x20000);
    memcpy(out, borrowed, n);
    return 1;
}
static unsigned char mock_request(void *);
#define BW_REMOTE_NAME_REQUEST mock_request
#include "bt_name_worker_under_test.h"
static void complete(unsigned status) {
    unsigned char event[12] = {0x1e, 0};
    uint32_t pointer = 0x20000, command = (uint32_t)(uintptr_t)bw_name_request.command;
    unsigned char *c = (unsigned char *)bw_name_request.command;
    c[0x28] = 5;
    memcpy(c + 0x2c, &pointer, sizeof(pointer));
    memcpy(event + 8, &command, sizeof(command));
    event[1] = status;
    memcpy(borrowed, "Phone", 5);
    bt_wireless_runtime_name_complete(event);
}
static unsigned char mock_request(void *command) {
    assert(command == bw_name_request.command);
    submits++;
    if (synchronous)
        complete(0);
    return (unsigned char)rc;
}
static void reset(void) {
    /* Test-only reset. Production never reuses pending SDK storage. */
    memset(&bw_name_request, 0, sizeof(bw_name_request));
    bw_name_result_reported = submits = synchronous = 0;
    now = 100;
    rc = BRN_SUBMIT_PENDING;
}
int main(void) {
    int fd = open("/dev/null", O_WRONLY);
    assert(fd >= 0 && !cp_log_start(fd, "name-test"));
    unsigned char out[BRN_NAME_MAX_BYTES];
    size_t n = 99;
    assert(!bt_wireless_runtime_peer_name("010203040506", out, &n));
    assert(submits == 1 && n == 99);
    assert(!bt_wireless_runtime_peer_name("010203040506", out, &n) && submits == 1);
    complete(0);
    memset(borrowed, 'X', sizeof(borrowed));
    assert(bt_wireless_runtime_peer_name("010203040506", out, &n));
    assert(n == 5 && !memcmp(out, "Phone", 5));
    complete(4); /* Duplicate completion cannot revoke copied data. */
    assert(bw_name_request.state == BRN_READY);
    assert(!bt_wireless_runtime_peer_name("010203040507", out, &n));
    assert(bw_name_request.state == BRN_RETIRED && submits == 1);
    reset();
    synchronous = 1;
    assert(bt_wireless_runtime_peer_name("010203040506", out, &n));
    assert(n == 5 && submits == 1); /* No lock held over synchronous callback. */
    reset();
    assert(!bt_wireless_runtime_peer_name("010203040506", out, &n));
    now += BRN_REQUEST_TIMEOUT_MS;
    assert(!bt_wireless_runtime_peer_name("010203040506", out, &n));
    assert(bw_name_request.state == BRN_RETIRED);
    complete(0);
    assert(bw_name_request.state == BRN_RETIRED && submits == 1);
    reset();
    rc = 1;
    assert(!bt_wireless_runtime_peer_name("010203040506", out, &n));
    assert(bw_name_request.state == BRN_FAILED);
    complete(0);
    assert(bw_name_request.state == BRN_FAILED);
    cp_log_stop();
    puts("BT Remote Name worker: single submit, synchronous/async copy, timeout, stale phone and "
         "late callbacks PASS");
    return 0;
}
