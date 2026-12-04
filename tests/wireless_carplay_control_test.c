#define _DARWIN_C_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
static int source_bind_error;
/* macOS has only one loopback IPv4 address. Verify the source-bind contract
 * with a mock while the connect/send/recv path uses a real loopback server. */
static int test_source_bind(int fd, const struct sockaddr *address, socklen_t length) {
    (void)fd;
    assert(length == sizeof(struct sockaddr_in) && address->sa_family == AF_INET);
    assert(ntohl(((const struct sockaddr_in *)address)->sin_addr.s_addr) == 0x7f000002);
    if (source_bind_error) {
        errno = source_bind_error;
        return -1;
    }
    return 0;
}
#define bind test_source_bind
#include "../src/carplay_manager/wlan/carplay_control.c"
#undef bind
#include <signal.h>
struct _DNSServiceRef_t {
    int pipe[2];
};
static cp_dnssd_browse_callback browse_callback;
static cp_dnssd_resolve_callback resolve_callback;
static cp_dnssd_address_callback address_callback;
static void *context;
static unsigned browses, resolves, addresses, freed;
static DNSServiceRef reference(void) {
    DNSServiceRef r = calloc(1, sizeof(*r));
    assert(r && !pipe(r->pipe));
    return r;
}
static int32_t browse(DNSServiceRef *r, uint32_t flags, uint32_t index, const char *type,
                      const char *domain, cp_dnssd_browse_callback callback, void *ctx) {
    assert(!flags && index && !strcmp(type, "_carplay-ctrl._tcp") && !strcmp(domain, "local."));
    *r = reference();
    browse_callback = callback;
    context = ctx;
    browses++;
    return 0;
}
static int32_t resolve(DNSServiceRef *r, uint32_t flags, uint32_t index, const char *name,
                       const char *type, const char *domain, cp_dnssd_resolve_callback callback,
                       void *ctx) {
    assert(!flags && index && name[0] && !strcmp(type, "_carplay-ctrl._tcp") &&
           !strcmp(domain, "local."));
    *r = reference();
    resolve_callback = callback;
    context = ctx;
    resolves++;
    return 0;
}
static int32_t address(DNSServiceRef *r, uint32_t flags, uint32_t index, uint32_t protocols,
                       const char *host, cp_dnssd_address_callback callback, void *ctx) {
    assert(!flags && index && protocols == 3 && !strcmp(host, "phone.local."));
    *r = reference();
    address_callback = callback;
    context = ctx;
    addresses++;
    return 0;
}
static int fd(DNSServiceRef r) {
    return r->pipe[0];
}
static int32_t process(DNSServiceRef r) {
    (void)r;
    return 0;
}
static void deallocate(DNSServiceRef r) {
    close(r->pipe[0]);
    close(r->pipe[1]);
    free(r);
    freed++;
}
static const char token[] = "0123456789abcdef0123456789abcdef";
static void target(const char *gate, int valid) {
    char path[512];
    FILE *file;
    snprintf(path, sizeof(path), "%s.phone", gate);
    file = fopen(path, "w");
    assert(file);
    fprintf(file, "%s\n020000000002\n", valid ? token : "ffffffffffffffffffffffffffffffff");
    assert(!fclose(file) && !chmod(path, 0600));
}
static struct wcc_client *client(const char *gate) {
    struct in_addr ip;
    uint32_t index = if_nametoindex("lo0");
    struct cp_dnssd_api api = {0};
    if (!index)
        index = if_nametoindex("lo");
    assert(inet_pton(AF_INET, "127.0.0.1", &ip) == 1);
    api.browse = browse;
    api.resolve = resolve;
    api.address = address;
    api.socket_fd = fd;
    api.process = process;
    api.deallocate = deallocate;
    {
        struct wcc_client *c = wcc_open(&api, index, ip, gate, token, "02:00:00:00:00:01");
        assert(c && inet_pton(AF_INET, "127.0.0.2", &c->local) == 1);
        return c;
    }
}
static void service_found(struct wcc_client *c, const char *name) {
    browse_callback(c->browse, 2, c->index, 0, name, "_carplay-ctrl._tcp.", "local.", context);
}
static void selected(struct wcc_client *c, uint16_t port, uint64_t now) {
    static const unsigned char txt[] = {20,  'i', 'd', '=', '0', '2', ':', '0', '0', ':', '0',
                                        '0', ':', '0', '0', ':', '0', '0', ':', '0', '2'};
    service_found(c, "selected");
    wcc_tick(c, 1, 1, 0, now);
    assert(c->resolve);
    resolve_callback(c->resolve, 0, c->index, 0, "selected._carplay-ctrl._tcp.local.",
                     "phone.local.", port, sizeof(txt), txt, context);
    wcc_tick(c, 1, 1, 0, now + 1);
    assert(c->address_ref);
}
static void endpoint(struct wcc_client *c, const char *ip) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    assert(inet_pton(AF_INET, ip, &a.sin_addr) == 1);
    address_callback(c->address_ref, 2, c->index, 0, "phone.local.", (struct sockaddr *)&a, 120,
                     context);
}
static void pump(struct wcc_client *c, int busy) {
    fd_set rd, wr;
    int max = -1;
    struct timeval wait = {0, 20000};
    wcc_tick(c, 1, 1, 0, c->now + 1);
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    wcc_select(c, &rd, &wr, &max);
    assert(select(max + 1, &rd, &wr, NULL, &wait) >= 0);
    wcc_process(c, &rd, &wr, busy);
}
static void rejected_response(const char *gate, const char *reply, size_t size) {
    int pair[2];
    fd_set rd, wr;
    struct wcc_client *c = client(gate);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    c->fd = pair[0];
    c->stage = WCC_READING;
    c->attempts = 1;
    if (size)
        assert(send(pair[1], reply, size, 0) == (ssize_t)size);
    else {
        close(pair[1]);
        pair[1] = -1;
    }
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    FD_SET(c->fd, &rd);
    wcc_process(c, &rd, &wr, 0);
    assert(c->error && !c->accepted);
    if (pair[1] >= 0)
        close(pair[1]);
    wcc_close(c);
}
static unsigned occurrences(const char *text, const char *needle) {
    unsigned count = 0;
    while ((text = strstr(text, needle))) {
        count++;
        text += strlen(needle);
    }
    return count;
}
int main(void) {
    char dir[] = "/private/tmp/wcc-test.XXXXXX", gate[512], path[512], request[1024];
    struct wcc_client *c;
    FILE *diagnostics = tmpfile();
    int saved_stdout;
    char logs[32768];
    struct sockaddr_in server;
    socklen_t length = sizeof(server);
    int listener, peer;
    unsigned i;
    ssize_t received;
    static const char expected_prefix[] = "GET /ctrl-int/1/connect HTTP/1.1\r\nHost: 127.0.0.1:";
    assert(diagnostics);
    fflush(stdout);
    saved_stdout = dup(STDOUT_FILENO);
    assert(saved_stdout >= 0 && dup2(fileno(diagnostics), STDOUT_FILENO) >= 0);
    assert(!cp_log_start(STDOUT_FILENO, "WR"));
    signal(SIGPIPE, SIG_IGN);
    assert(mkdtemp(dir));
    snprintf(gate, sizeof(gate), "%s/gate", dir);
    c = client(gate);
    assert(c);
    wcc_tick(c, 0, 1, 0, 0);
    assert(!browses);
    wcc_tick(c, 1, 1, 0, 0);
    wcc_tick(c, 1, 1, 0, 0); /* Same missing reason must not flood. */
    target(gate, 0);
    wcc_tick(c, 1, 1, 0, 1);
    assert(!browses);
    wcc_tick(c, 1, 1, 0, 1); /* Same stale token reason must not flood. */
    snprintf(path, sizeof(path), "%s.phone", gate);
    assert(!chmod(path, 0644));
    wcc_tick(c, 1, 1, 0, 1);
    target(gate, 1);
    {
        FILE *bad = fopen(path, "w");
        assert(bad && fputs("short", bad) >= 0 && !fclose(bad));
        wcc_tick(c, 1, 1, 0, 1);
        target(gate, 1);
        bad = fopen(path, "r+");
        assert(bad && !fseek(bad, 32, SEEK_SET) && fputc('x', bad) != EOF && !fclose(bad));
        wcc_tick(c, 1, 1, 0, 1);
        target(gate, 1);
        bad = fopen(path, "r+");
        assert(bad && !fseek(bad, 33, SEEK_SET) && fputc('z', bad) != EOF && !fclose(bad));
        wcc_tick(c, 1, 1, 0, 1);
        target(gate, 1);
    }
    wcc_tick(c, 1, 0, 0, 2);
    {
        fd_set rd, wr;
        FD_ZERO(&rd);
        FD_ZERO(&wr);
        wcc_process(c, &rd, &wr, 1);
        wcc_tick(c, 1, 0, 1, 2);
        wcc_process(c, &rd, &wr, 1);
    }
    assert(!browses);
    wcc_tick(c, 1, 1, 0, 3);
    assert(browses == 1);
    service_found(c, "wrong-phone");
    wcc_tick(c, 1, 1, 0, 4);
    {
        static const unsigned char wrong[] = {15,  'i', 'd', '=', '0', '2', '0', '0',
                                              '0', '0', '0', '0', '0', '0', '0', '3'};
        resolve_callback(c->resolve, 0, c->index, 0, "wrong-phone", "phone.local.", htons(1),
                         sizeof(wrong), wrong, context);
    }
    wcc_tick(c, 1, 1, 0, 5);
    assert(!addresses && !c->attempts);
    service_found(c, "duplicate-id");
    wcc_tick(c, 1, 1, 0, 5);
    {
        static const unsigned char duplicate[] = {
            15, 'i', 'd', '=', '0', '2', '0', '0', '0', '0', '0', '0', '0', '0', '0', '2',
            15, 'i', 'd', '=', '0', '2', '0', '0', '0', '0', '0', '0', '0', '0', '0', '2'};
        resolve_callback(c->resolve, 0, c->index, 0, "duplicate-id", "phone.local.", htons(1),
                         sizeof(duplicate), duplicate, c);
    }
    wcc_tick(c, 1, 1, 0, 5);
    assert(!addresses && !c->attempts);
    listener = socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0);
    memset(&server, 0, sizeof(server));
    server.sin_family = AF_INET;
    server.sin_addr.s_addr = htonl(INADDR_ANY);
    assert(!bind(listener, (struct sockaddr *)&server, sizeof(server)) && !listen(listener, 4));
    assert(!getsockname(listener, (struct sockaddr *)&server, &length));
    selected(c, server.sin_port, 6);
    endpoint(c, "127.0.0.2");
    assert(c->stage == WCC_ADDRESS); /* Self endpoint. */
    endpoint(c, "192.0.2.1");
    assert(c->stage == WCC_ADDRESS); /* Outside bound subnet. */
    endpoint(c, "127.255.255.255");
    assert(c->stage == WCC_ADDRESS);
    endpoint(c, "127.0.0.1");
    wcc_tick(c, 1, 1, 0, 8);
    assert(c->attempts == 1);
    for (i = 0; i < 10 && c->stage != WCC_READING; i++)
        pump(c, 0);
    assert(c->stage == WCC_READING);
    peer = accept(listener, NULL, NULL);
    assert(peer >= 0);
    received = recv(peer, request, sizeof(request) - 1, 0);
    assert(received > 0);
    request[received] = 0;
    assert(!strncmp(request, expected_prefix, sizeof(expected_prefix) - 1));
    assert(strstr(request, "\r\nUser-Agent: AirPlay/950.7.1\r\nAirPlay-Receiver-Device-ID: "
                           "020000000001\r\nConnection: close\r\n\r\n"));
    assert(fcntl(c->fd, F_GETFD) & FD_CLOEXEC);
    assert(send(peer, "HTTP/1.1 2", 10, 0) == 10);
    pump(c, 0);
    assert(!c->accepted);
    assert(send(peer, "00 OK\r\n", 7, 0) == 7);
    pump(c, 0);
    assert(c->accepted && c->fd < 0);
    close(peer);
    wcc_tick(c, 1, 0, 0, 10);
    wcc_tick(c, 1, 1, 0, 11);
    assert(browses == 1); /* No duplicate after success/restart. */
    wcc_tick(c, 0, 1, 0, 12);
    wcc_tick(c, 1, 1, 0, 13);
    assert(browses == 2);
    selected(c, server.sin_port, 14);
    endpoint(c, "127.0.0.1");
    wcc_tick(c, 1, 1, 0, 16);
    assert(c->fd >= 0 && c->attempts == 1);
    pump(c, 1); /* Incoming AirPlay socket is ready in the same select iteration. */
    assert(c->fd < 0 && !c->browse);
    peer = accept(listener, NULL, NULL);
    assert(peer >= 0);
    assert(recv(peer, request, sizeof(request), 0) == 0);
    close(peer);
    wcc_tick(c, 1, 1, 0, 17);
    selected(c, server.sin_port, 18);
    wcc_tick(c, 1, 1, 0, 6000);
    assert(!c->address_ref && !c->browse);
    wcc_tick(c, 1, 1, 0, 8999);
    assert(!c->browse);
    wcc_tick(c, 1, 1, 0, 9000);
    assert(c->browse);
    browse_callback(c->browse, 0, c->index, -65563, "", "", "", c);
    wcc_tick(c, 1, 1, 0, 9001);
    assert(!c->browse);
    wcc_close(c);
    c = client(gate);
    assert(c);
    wcc_tick(c, 1, 1, 0, 0);
    selected(c, server.sin_port, 1);
    {
        struct sockaddr_in6 v6;
        memset(&v6, 0, sizeof(v6));
        v6.sin6_family = AF_INET6;
        c->has6 = 1;
        assert(inet_pton(AF_INET6, "fe80::1", &c->local6) == 1);
        assert(inet_pton(AF_INET6, "fe80::2", &v6.sin6_addr) == 1);
        address_callback(c->address_ref, 2, c->index + 1, 0, "phone.local.", (struct sockaddr *)&v6,
                         120, c);
        assert(c->stage == WCC_ADDRESS);
        address_callback(c->address_ref, 2, c->index, 0, "phone.local.", (struct sockaddr *)&v6,
                         120, c);
        assert(c->stage == WCC_ENDPOINT &&
               ((struct sockaddr_in6 *)&c->remote)->sin6_scope_id == c->index);
        browse_callback(c->browse, 0, c->index, 0, "selected", "_carplay-ctrl._tcp.", "local.", c);
        wcc_tick(c, 1, 1, 0, 3);
        assert(c->fd < 0 && !c->attempts);
    }
    wcc_close(c);
    c = client(gate);
    assert(c);
    for (i = 0; i < 3; i++) {
        unsigned j;
        uint64_t now = (uint64_t)i * 10000;
        wcc_tick(c, 1, 1, 0, now);
        selected(c, server.sin_port, now + 1);
        endpoint(c, "127.0.0.1");
        wcc_tick(c, 1, 1, 0, now + 3);
        for (j = 0; j < 10 && c->stage != WCC_READING; j++)
            pump(c, 0);
        assert(c->stage == WCC_READING);
        peer = accept(listener, NULL, NULL);
        assert(peer >= 0);
        assert(recv(peer, request, sizeof(request), 0) > 0);
        assert(send(peer, "HTTP/1.1 500 Failed\r\n", 21, 0) == 21);
        pump(c, 0);
        close(peer);
        assert(c->error && !c->accepted);
        wcc_tick(c, 1, 1, 0, now + 4);
    }
    assert(c->attempts == 3 && !c->browse && c->fd < 0);
    wcc_tick(c, 1, 1, 0, 100000);
    assert(!c->browse);
    wcc_close(c);
    c = client(gate);
    wcc_tick(c, 1, 1, 0, 0);
    selected(c, server.sin_port, 1);
    assert(!txt_matches(c, (const unsigned char *)"", 0));
    {
        static const unsigned char truncated[] = {4, 'i'};
        static const unsigned char malformed[] = {4, 'i', 'd', '=', 'x'};
        assert(!txt_matches(c, truncated, sizeof(truncated)));
        assert(!txt_matches(c, malformed, sizeof(malformed)));
    }
    endpoint(c, "127.0.0.1");
    source_bind_error = EADDRNOTAVAIL;
    wcc_tick(c, 1, 1, 0, 3);
    assert(c->error);
    source_bind_error = 0;
    wcc_tick(c, 1, 1, 0, 4);
    wcc_close(c);
    rejected_response(gate, NULL, 0);
    rejected_response(gate, "HTTP/1.1 200x\r\n", 15);
    {
        char oversized[1023];
        memset(oversized, 'x', sizeof(oversized));
        rejected_response(gate, oversized, sizeof(oversized));
    }
    close(listener);
    snprintf(path, sizeof(path), "%s.phone", gate);
    unlink(path);
    rmdir(dir);
    assert(resolves >= 4 && addresses >= 3 && freed > 0);
    cp_log_stop();
    fflush(stdout);
    assert(dup2(saved_stdout, STDOUT_FILENO) >= 0);
    close(saved_stdout);
    rewind(diagnostics);
    received = fread(logs, 1, sizeof(logs) - 1, diagnostics);
    assert(received > 0 && !ferror(diagnostics));
    logs[received] = 0;
    fclose(diagnostics);
    assert(occurrences(logs, "target_unavailable reason=missing") == 1);
    assert(occurrences(logs, "target_unavailable reason=token_mismatch") == 1);
    assert(strstr(logs, "target_unavailable reason=permissions"));
    assert(strstr(logs, "target_unavailable reason=size"));
    assert(strstr(logs, "target_unavailable reason=format"));
    assert(strstr(logs, "target_unavailable reason=identity_format"));
    assert(strstr(logs, "operation=response_eof stage=read attempt=1 errno=0"));
    assert(strstr(logs, "status=200 reason=malformed_status"));
    assert(strstr(logs, "operation=response_status_too_long"));
    assert(strstr(logs, "reason=txt_id_mismatch"));
    assert(strstr(logs, "reason=txt_id_duplicate"));
    assert(strstr(logs, "reason=txt_id_missing"));
    assert(strstr(logs, "reason=txt_truncated"));
    assert(strstr(logs, "reason=txt_id_malformed"));
    assert(occurrences(logs, "reason=self_address") == 1);
    assert(strstr(logs, "reason=outside_ap_subnet"));
    assert(strstr(logs, "reason=broadcast"));
    assert(strstr(logs, "reason=authorization_revoked"));
    assert(strstr(logs, "reason=airplay_busy_or_gate_closed"));
    assert(strstr(logs, "cancelled reason=service_removed"));
    assert(strstr(logs, "timeout=1 stage=address"));
    assert(strstr(logs, "dnssd_error=-65563"));
    assert(occurrences(logs, "reason=attempt_limit") == 1);
    assert(occurrences(logs, "paused reason=dnssd_unavailable stage=idle attempt=0 pending=0") ==
           1);
    assert(strstr(logs, "status=500 reason=http_status attempt=3"));
    {
        char expected[128];
        snprintf(expected, sizeof(expected),
                 "operation=bind stage=endpoint attempt=1 errno=%d dnssd_error=0", EADDRNOTAVAIL);
        assert(strstr(logs, expected));
    }
    assert(!strstr(logs, token) && !strstr(logs, "020000000002") && !strstr(logs, "phone.local."));
    puts("CarPlay control diagnostics: negative reasons, errno, DNS-SD codes and suppression PASS");
    puts("CarPlay control: token/phone binding, multiple phones, scoped address, exact HTTP, "
         "fragmentation, cancellation, timeout, daemon loss and duplicate suppression PASS");
    return 0;
}
