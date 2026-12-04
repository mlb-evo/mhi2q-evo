#define _POSIX_C_SOURCE 200809L
#include "../src/common/carplay_video/receiver_ipc.h"
#include <arpa/inet.h>
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/un.h>
#include <unistd.h>
extern unsigned cp_positive_setters;
static void *service(void *context) {
    int listener = *(int *)context;
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    unsigned char bytes[112];
    size_t n = 0;
    while (n < sizeof(bytes)) {
        ssize_t got = recv(fd, bytes + n, sizeof(bytes) - n, 0);
        assert(got > 0);
        n += (size_t)got;
    }
    /* Independent private IPC layout: scoped IPv6 addresses, no native padding. */
    assert(!memcmp(bytes, "CVR2\1\0\0\0", 8));
    assert(bytes[8] == 6 && bytes[32] == 6 && bytes[31] == 1 && bytes[55] == 1);
    struct cv_request request;
    assert(cv_decode_request(&request, bytes));
    assert(request.bind.version == CP_IP_V6 && request.peer.bytes[15] == 1);
    const unsigned char reply[] = {'C', 'V', 'R', '2', 0, 0, 0x17, 0xd4};
    assert(send(fd, reply, sizeof(reply), 0) == sizeof(reply));
    assert(recv(fd, bytes, 1, 0) == 0);
    close(fd);
    return NULL;
}
int main(void) {
    struct cv_request request = {0}, decoded;
    struct sockaddr_in6 v6 = {0};
    v6.sin6_family = AF_INET6;
    assert(inet_pton(AF_INET6, "fe80::1234", &v6.sin6_addr) == 1);
    v6.sin6_scope_id = 7;
    cp_ip_v6(&request.peer, &v6);
    request.bind = request.peer;
    request.mode = CV_AES_CTR;
    unsigned char wire[CV_REQUEST_BYTES];
    cv_encode_request(wire, &request);
    assert(sizeof(wire) == 112 && wire[12] == 7 && wire[36] == 7);
    assert(cv_decode_request(&decoded, wire));
    struct sockaddr_storage actual;
    assert(cp_ip_sockaddr(&decoded.peer, 1234, &actual) == sizeof(v6));
    assert(cp_ip_matches(&request.peer, &actual));
    ((struct sockaddr_in6 *)&actual)->sin6_scope_id = 8;
    assert(!cp_ip_matches(&request.peer, &actual));
    wire[9] = 1;
    assert(!cv_decode_request(&decoded, wire));
    wire[9] = 0;
    wire[12] = 0;
    assert(!cv_decode_request(&decoded, wire));
    assert(inet_pton(AF_INET6, "::1", &v6.sin6_addr) == 1);
    v6.sin6_scope_id = 0;
    cp_ip_v6(&request.peer, &v6);
    request.bind = request.peer;
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0);
    struct sockaddr_un address = {0};
    address.sun_family = AF_UNIX;
    assert(strlen(CV_CONTROL_PATH) < sizeof(address.sun_path));
    strcpy(address.sun_path, CV_CONTROL_PATH);
    unlink(address.sun_path);
    assert(!bind(listener, (struct sockaddr *)&address, sizeof(address)) && !listen(listener, 1));
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, service, &listener));
    uint16_t port = 0;
    int fd = cv_client_open_progress(&request, &port, 0, NULL, NULL);
    assert(fd >= 0 && port == 6100 && cp_positive_setters >= 2);
    assert((fcntl(fd, F_GETFL) & O_NONBLOCK) && (fcntl(fd, F_GETFD) & FD_CLOEXEC));
    cv_client_close(fd);
    assert(!pthread_join(thread, NULL));
    close(listener);
    unlink(address.sun_path);
    return 0;
}
