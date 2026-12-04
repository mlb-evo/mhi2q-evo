#define _POSIX_C_SOURCE 200809L
static unsigned char fake_query(void *, unsigned char);
#define BT_SDP_QUERY_ADDRESS fake_query
#include "../src/hook_btstack/bt_sdp.c"
#include <assert.h>
#include <stdlib.h>
static unsigned calls;
static int current = 1;
int bt_cm_session_current(void) {
    return current;
}
int bt_rfcomm_prepare(int fd) {
    (void)fd;
    return 1;
}
void bt_rfcomm_on_sdp(uint32_t remote, const unsigned char *data, unsigned size) {
    (void)remote;
    (void)data;
    (void)size;
    assert(0);
}
static unsigned char fake_query(void *object, unsigned char mode) {
    unsigned char *p = object;
    ++calls;
    assert(!mode && p[0xc] == 6 && bt_sdp_read_u16(p + 0x14) == 26 &&
           bt_sdp_read_u32(p + 8) == 0x3000);
    assert(!memcmp(
        payload,
        "\x35\x11\x1c\0\0\0\0\xde\xca\xfa\xde\xde\xca\xde\xaf\xde\xca\xca\xfe\2\xa0\x35\3\x09\0\4",
        26));
    return 2;
}
static void put(int fd, off_t offset, uint32_t value) {
    assert(pwrite(fd, &value, 4, offset) == 4);
}
int main(void) {
    FILE *f = tmpfile();
    int fd;
    struct sdp_capture copy = {0};
    unsigned char data[4] = {1, 2, 3, 4}, event[12] = {0};
    uint32_t identity;
    assert(f);
    fd = fileno(f);
    assert(ftruncate(fd, 0x5000) == 0);
    assert(!cp_log_start(STDERR_FILENO, "sdp-test"));
    assert(bt_sdp_submit_remote(fd, 0x3000) == -1 && !calls);
    assert(bt_sdp_begin_generation(1));
    assert(bt_sdp_submit_remote(fd, 0x3000) == 0 && !calls);
    put(fd, 0x300c, 1);
    put(fd, 0x3024, 3u << 16);
    put(fd, 0x31b8, 0x31b8);
    put(fd, 0x31bc, 0x31b8);
    put(fd, 0x322c, 0x4000);
    put(fd, 0x400c, 6); /* Literal foreign query request discriminator. */
    /* Capture replay: native request is active, pending queue is empty. The
     * first connected snapshot must submit now, before the 70 ms idle window;
     * no idle/stability polling occurs. Native scheduling has its own ARM test. */
    assert(bt_sdp_submit_remote(fd, 0x3000) == 1 && calls == 1);
    assert(observed_valid && observed_active == 0x4000 && observed_request == 6);
    uint32_t active;
    assert(pread(fd, &active, sizeof(active), 0x322c) == sizeof(active) && active == 0x4000);
    put(fd, 0x31b8, 0x4100);
    bt_sdp_observe_queue(fd, 0x3000, active, 0x4100, 0x31b8);
    assert(observed_first == 0x4100 && observed_last == 0x31b8);
    assert(bt_sdp_submit_remote(fd, 0x3000) == -1 && calls == 1);
    fclose(f); /* Callback must not use the closed observation fd. */
    event[0] = 0x47;
    identity = (uint32_t)(uintptr_t)query_storage;
    memcpy(event + 8, &identity, 4);
    ((unsigned char *)query_storage)[0x2e] = 3;
    bt_sdp_callback(event);
    assert(mailbox.count == 1 && mailbox.matched && mailbox.copy_ok && mailbox.error == 3);
    uint32_t *old_query = query_storage;
    bt_sdp_retire();
    assert(bt_sdp_begin_generation(2) && query_storage != old_query);
    bt_sdp_callback(event); /* Old query pointer cannot complete the new generation. */
    assert(!mailbox.count);
    current = 0;
    identity = (uint32_t)(uintptr_t)query_storage;
    memcpy(event + 8, &identity, 4);
    bt_sdp_callback(event);
    assert(!mailbox.count); /* Disconnected generation cannot open RFCOMM. */
    sdp_capture_event(&copy, 1, 0x46, 0, 0, data, 4);
    memset(data, 0, sizeof(data));
    assert(copy.data[0] == 1 && copy.data[3] == 4); /* No borrowed pointer retained. */
    sdp_capture_event(&copy, 1, 0x48, 210, 0, NULL, 0);
    assert(copy.count == 2 && copy.event == 0x46); /* Preserve first event, flag duplicate. */
    memset(&copy, 0, sizeof(copy));
    sdp_capture_event(&copy, 1, 0x46, 0, 0, data, 1025);
    assert(!copy.copy_ok);
    memset(&copy, 0, sizeof(copy));
    sdp_capture_event(&copy, 1, 0x46, 0, 0, NULL, 4);
    assert(!copy.copy_ok);
    memset(&copy, 0, sizeof(copy));
    sdp_capture_event(&copy, 0, 0x46, 0, 0, data, 4);
    assert(!copy.copy_ok && !copy.matched);
    cp_log_stop();
    return 0;
}
