/* Only the unavailable carplay0 address is substituted; server/worker are real. */
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/usb/airplay/server.h"
#include <arpa/inet.h>
#include <assert.h>
#include <string.h>
#include <unistd.h>
int cm_test_wired_open_usb(struct usb_airplay_server *s, uint64_t epoch, const char *helper) {
    assert(epoch == (uint64_t)getpid());
    struct sockaddr_in6 local;
    memset(&local, 0, sizeof(local));
    local.sin6_family = AF_INET6;
#ifdef __APPLE__
    local.sin6_len = sizeof(local);
#endif
    assert(inet_pton(AF_INET6, "::1", &local.sin6_addr) == 1);
    return usb_airplay_server_open(s, &local, 0, epoch, 1, helper);
}
