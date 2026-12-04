#include "../src/common/async_log.h"
#include <unistd.h>
#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/wlan/mdns.h"
#include <assert.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static void dispatch(struct wm_client *m) {
    fd_set rd;
    int max = -1;
    struct timeval delay = {0, 0};
    FD_ZERO(&rd);
    assert(wm_select(m, &rd, &max));
    assert(select(max + 1, &rd, NULL, NULL, &delay) >= 0);
    wm_process(m, &rd);
}
static void publish(struct wm_client *m, uint64_t now) {
    wm_tick(m, 1, now);
    dispatch(m);
    wm_tick(m, 1, now + 1);
    dispatch(m);
}
int main(int argc, char **argv) {
    assert(!cp_log_start(STDOUT_FILENO, "WR"));
    void *lib;
    unsigned (*count)(unsigned);
    void (*fail)(int, int, int), (*broken)(void), (*strict)(void);
    const unsigned char *(*txt)(unsigned *);
    struct wm_client *m;
    struct in_addr ip;
    unsigned char pk[32] = {0};
    unsigned length, at, i;
    const unsigned char *bytes;
    static const char *expected[] = {
        "deviceid=02:00:00:00:00:01",
        "features=0x5653aee2,0x61",
        "flags=0x4",
        "model=AUDI 7369",
        "srcvers=950.7.1",
        "protovers=1.1",
        "pi=01234567-identity",
        "pk=0000000000000000000000000000000000000000000000000000000000000000"};
    assert((argc == 2 || argc == 3) && !setenv("WCP_TEST_DNSSD_LIBRARY", argv[1], 1));
    lib = dlopen(argv[1], RTLD_NOW);
    assert(lib);
    *(void **)(&count) = dlsym(lib, "wm_mock_count");
    *(void **)(&fail) = dlsym(lib, "wm_mock_fail");
    *(void **)(&broken) = dlsym(lib, "wm_mock_break");
    *(void **)(&strict) = dlsym(lib, "wm_mock_strict");
    *(void **)(&txt) = dlsym(lib, "wm_mock_txt");
    assert(count && fail && broken && strict && txt);
    strict();
    assert(inet_pton(AF_INET, "127.0.0.1", &ip) == 1);
    m = wm_open(ip, 7000, "02:00:00:00:00:01", "01234567-identity", pk);
    assert(m && count(0) == 1 && !count(1) && !count(2));
    wm_tick(m, 0, 0);
    assert(!count(1) && !count(2));
    publish(m, 1);
    assert(count(1) == 1 && count(2) == 1);
    bytes = txt(&length);
    at = 0;
    for (i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        unsigned n = bytes[at++];
        assert(n == strlen(expected[i]) && !memcmp(bytes + at, expected[i], n));
        at += n;
    }
    assert(at == length);
    if (argc == 3) {
        FILE *output = fopen(argv[2], "wb");
        assert(output);
        assert(fwrite(bytes, 1, length, output) == length);
        assert(!fclose(output));
    }
    wm_tick(m, 1, 1000);
    assert(count(1) == 1 && count(2) == 1); /* No periodic re-publication. */
    wm_tick(m, 0, 1001);
    assert(count(3) == 2); /* Both SRV/TXT/PTR and separate A withdrawn. */
    publish(m, 1002);
    assert(count(1) == 2 && count(2) == 2);
    broken();
    dispatch(m);
    wm_tick(m, 1, 1003);
    assert(count(3) == 4);
    publish(m, 2000);
    assert(count(2) == 2); /* Retry backoff. */
    publish(m, 4000);
    assert(count(2) == 3);
    wm_tick(m, 0, 4002);
    fail(0, 1, 0);
    publish(m, 4003);
    assert(count(2) == 3); /* Failed A must never publish the service. */
    wm_tick(m, 1, 4005);
    fail(0, 0, 1);
    publish(m, 7000);
    wm_tick(m, 1, 7002);
    fail(0, 0, 0);
    publish(m, 10000);
    assert(count(2) == 5);
    wm_close(m);
    fail(1, 0, 0);
    assert(!wm_open(ip, 7000, "02:00:00:00:00:01", "01234567-identity", pk));
    dlclose(lib);
    cp_log_puts("DNS-SD gate, A/SRV/TXT, callback failures and daemon loss recovery passed");
    cp_log_stop();
    return 0;
}
