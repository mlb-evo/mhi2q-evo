#define _POSIX_C_SOURCE 200809L
#include "../../common/async_log.h"
#include "carplay_control.h"
#include "../dnssd/runtime.h"
#include "../profile/info.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <unistd.h>
#define WCC_RETRY_MS 3000u
#define WCC_OPERATION_MS 5000u
#define WCC_MAX_ATTEMPTS 3u
struct wcc_candidate {
    char name[WCC_DNS_NAME_BYTES];
    unsigned used, tried;
};
struct wcc_client {
    struct cp_dnssd_api api;
    DNSServiceRef browse, resolve, address_ref;
    uint32_t index;
    struct in_addr local, mask;
    struct in6_addr local6;
    unsigned has6, authorised, accepted, attempts, stage, selected, cancelled;
    int error, fd;
    const char *target_reason, *pause_reason;
    uint64_t rejection_bits;
    uint64_t now, deadline, retry_at;
    struct sockaddr_storage remote;
    socklen_t remote_length;
    uint16_t port;
    char gate[512], token[WCC_TOKEN_BYTES + 1], target[WCC_ID_HEX_BYTES + 1];
    char device[WCC_ID_HEX_BYTES + 1], host[WCC_DNS_NAME_BYTES];
    struct wcc_candidate candidates[WCC_MAX_CANDIDATES];
    char request[WCC_HTTP_BYTES], response[WCC_HTTP_BYTES];
    size_t request_length, sent, received;
};
enum {
    WCC_IDLE,
    WCC_RESOLVING,
    WCC_ADDRESS,
    WCC_ENDPOINT,
    WCC_CONNECTING,
    WCC_SENDING,
    WCC_READING
};
/* Diagnostic suppression is scoped to an authorization epoch; no phone IDs,
 * service names, addresses or session tokens are emitted. */
enum {
    WCC_REJECT_BROWSE,
    WCC_REJECT_CAPACITY,
    WCC_REJECT_TXT_SHAPE,
    WCC_REJECT_TXT_DUPLICATE,
    WCC_REJECT_TXT_ID,
    WCC_REJECT_TXT_MISMATCH,
    WCC_REJECT_TXT_MISSING,
    WCC_REJECT_RESOLVE,
    WCC_REJECT_ADDRESS_SCOPE,
    WCC_REJECT_IPV4_RESERVED,
    WCC_REJECT_SELF,
    WCC_REJECT_SUBNET,
    WCC_REJECT_BROADCAST,
    WCC_REJECT_IPV6_SCOPE,
    WCC_REJECT_FAMILY
};
static const char *stage_name(unsigned stage) {
    static const char *const names[] = {"idle",    "resolve", "address", "endpoint",
                                        "connect", "send",    "read"};
    return stage < sizeof(names) / sizeof(names[0]) ? names[stage] : "unknown";
}
static void reject_once(struct wcc_client *c, unsigned bit, const char *reason) {
    uint64_t mask = UINT64_C(1) << bit;
    if (!(c->rejection_bits & mask)) {
        cp_log_printf("carplay_control=candidate_rejected reason=%s stage=%s attempt=%u\n", reason,
                      stage_name(c->stage), c->attempts);
        c->rejection_bits |= mask;
    }
}
static void failure(struct wcc_client *c, const char *operation, int system_error,
                    int dnssd_error) {
    cp_log_printf("carplay_control=operation_failed operation=%s stage=%s attempt=%u errno=%d "
                  "dnssd_error=%d\n",
                  operation, stage_name(c->stage), c->attempts, system_error, dnssd_error);
    c->error = dnssd_error ? dnssd_error : -1;
}
static int target_failure(struct wcc_client *c, const char *reason, int system_error) {
    if (!c->target_reason || strcmp(c->target_reason, reason)) {
        cp_log_printf("carplay_control=target_unavailable reason=%s errno=%d\n", reason,
                      system_error);
        c->target_reason = reason;
    }
    return 0;
}
static void reset(struct wcc_client *c);
static void pause_client(struct wcc_client *c, const char *reason) {
    if (!c->pause_reason || strcmp(c->pause_reason, reason)) {
        cp_log_printf("carplay_control=paused reason=%s stage=%s attempt=%u pending=%u\n", reason,
                      stage_name(c->stage), c->attempts, c->stage != WCC_IDLE);
        c->pause_reason = reason;
    }
    reset(c);
}
static void release(struct wcc_client *c, DNSServiceRef *ref) {
    if (*ref)
        c->api.deallocate(*ref);
    *ref = NULL;
}
static void operation_close(struct wcc_client *c) {
    release(c, &c->resolve);
    release(c, &c->address_ref);
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    c->stage = WCC_IDLE;
    c->sent = c->received = 0;
    c->remote_length = 0;
}
static void reset(struct wcc_client *c) {
    operation_close(c);
    release(c, &c->browse);
    memset(c->candidates, 0, sizeof(c->candidates));
    c->cancelled = 0;
}
static int descriptor(struct wcc_client *c, DNSServiceRef ref) {
    int fd = c->api.socket_fd(ref);
    if (fd < 0 || fd >= FD_SETSIZE) {
        errno = fd < 0 ? EBADF : EOVERFLOW;
        return 0;
    }
    return cp_dnssd_private_fd(&c->api, ref);
}
static int read_target(struct wcc_client *c) {
    struct stat before, after;
    unsigned char bytes[WCC_TARGET_BYTES];
    int fd;
    ssize_t n;
    if (lstat(c->gate, &before))
        return target_failure(c, errno == ENOENT ? "missing" : "lstat", errno);
    if (!S_ISREG(before.st_mode))
        return target_failure(c, "not_regular", 0);
    if (before.st_size != sizeof(bytes))
        return target_failure(c, "size", 0);
    if (before.st_mode & 077)
        return target_failure(c, "permissions", 0);
    fd = open(c->gate, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return target_failure(c, "open", errno);
    if (fstat(fd, &after)) {
        int saved = errno;
        close(fd);
        return target_failure(c, "fstat", saved);
    }
    if (before.st_dev != after.st_dev || before.st_ino != after.st_ino) {
        close(fd);
        return target_failure(c, "file_changed", 0);
    }
    n = read(fd, bytes, sizeof(bytes));
    {
        int saved = n < 0 ? errno : 0;
        close(fd);
        if (n != sizeof(bytes))
            return target_failure(c, "read", saved);
    }
    if (memcmp(bytes, c->token, WCC_TOKEN_BYTES))
        return target_failure(c, "token_mismatch", 0);
    if (bytes[WCC_TOKEN_BYTES] != '\n' || bytes[WCC_TARGET_BYTES - 1] != '\n')
        return target_failure(c, "format", 0);
    if (!wcc_normalize_id(bytes + WCC_TOKEN_BYTES + 1, WCC_ID_HEX_BYTES, c->target))
        return target_failure(c, "identity_format", 0);
    c->target_reason = NULL;
    return 1;
}
static void browse_reply(DNSServiceRef ref, DNSServiceFlags flags, uint32_t index,
                         DNSServiceErrorType error, const char *name, const char *type,
                         const char *domain, void *context) {
    struct wcc_client *c = context;
    unsigned i;
    (void)ref;
    if (error) {
        failure(c, "browse_callback", 0, error);
        return;
    }
    if (index != c->index || !name || strlen(name) >= WCC_DNS_NAME_BYTES ||
        (strcasecmp(type, WCC_SERVICE_TYPE) && strcasecmp(type, WCC_SERVICE_TYPE ".")) ||
        strcasecmp(domain, "local.")) {
        reject_once(c, WCC_REJECT_BROWSE, "browse_scope_or_metadata");
        return;
    }
    for (i = 0; i < WCC_MAX_CANDIDATES; i++)
        if (c->candidates[i].used && !strcmp(c->candidates[i].name, name)) {
            if (!(flags & CP_DNSSD_ADD)) {
                c->candidates[i].used = 0;
                if (c->stage != WCC_IDLE && c->selected == i) {
                    cp_log_printf(
                        "carplay_control=cancelled reason=service_removed stage=%s attempt=%u\n",
                        stage_name(c->stage), c->attempts);
                    c->cancelled = 1;
                }
            }
            return;
        }
    if (!(flags & CP_DNSSD_ADD)) {
        return;
    }
    for (i = 0; i < WCC_MAX_CANDIDATES; i++)
        if (!c->candidates[i].used) {
            strcpy(c->candidates[i].name, name);
            c->candidates[i].used = 1;
            c->candidates[i].tried = 0;
            return;
        }
    reject_once(c, WCC_REJECT_CAPACITY, "candidate_limit");
}
static int txt_matches(struct wcc_client *c, const unsigned char *txt, size_t length) {
    size_t at = 0;
    unsigned found = 0;
    char id[WCC_ID_HEX_BYTES + 1];
    while (at < length) {
        size_t n = txt[at++];
        if (n > length - at) {
            reject_once(c, WCC_REJECT_TXT_SHAPE, "txt_truncated");
            return 0;
        }
        if (n >= WCC_TXT_ID_PREFIX_BYTES && (txt[at] == 'i' || txt[at] == 'I') &&
            (txt[at + 1] == 'd' || txt[at + 1] == 'D') && txt[at + 2] == '=') {
            if (found++) {
                reject_once(c, WCC_REJECT_TXT_DUPLICATE, "txt_id_duplicate");
                return 0;
            }
            if (!wcc_normalize_id(txt + at + WCC_TXT_ID_PREFIX_BYTES, n - WCC_TXT_ID_PREFIX_BYTES,
                                  id)) {
                reject_once(c, WCC_REJECT_TXT_ID, "txt_id_malformed");
                return 0;
            }
            if (strcmp(id, c->target)) {
                reject_once(c, WCC_REJECT_TXT_MISMATCH, "txt_id_mismatch");
                return 0;
            }
        }
        at += n;
    }
    if (!found)
        reject_once(c, WCC_REJECT_TXT_MISSING, "txt_id_missing");
    return found == 1;
}
static void resolve_reply(DNSServiceRef ref, DNSServiceFlags flags, uint32_t index,
                          DNSServiceErrorType error, const char *full, const char *host,
                          uint16_t port, uint16_t length, const unsigned char *txt, void *context) {
    struct wcc_client *c = context;
    (void)ref;
    (void)flags;
    (void)full;
    if (error) {
        failure(c, "resolve_callback", 0, error);
        return;
    }
    if (index != c->index || !port || !host || strlen(host) >= sizeof(c->host)) {
        reject_once(c, WCC_REJECT_RESOLVE, "resolve_scope_or_metadata");
        c->cancelled = 1;
        return;
    }
    if (!txt_matches(c, txt, length)) {
        c->cancelled = 1;
        return;
    }
    strcpy(c->host, host);
    c->port = port;
    c->stage = WCC_ADDRESS;
    cp_log_puts("carplay_control=target_matched");
}
static void address_reply(DNSServiceRef ref, DNSServiceFlags flags, uint32_t index,
                          DNSServiceErrorType error, const char *host,
                          const struct sockaddr *address, uint32_t ttl, void *context) {
    struct wcc_client *c = context;
    (void)ref;
    (void)host;
    (void)ttl;
    if (error) {
        failure(c, "address_callback", 0, error);
        return;
    }
    if (!(flags & CP_DNSSD_ADD) || c->stage != WCC_ADDRESS) {
        return;
    }
    if (index != c->index || !address) {
        reject_once(c, WCC_REJECT_ADDRESS_SCOPE, "address_scope_or_metadata");
        return;
    }
    memset(&c->remote, 0, sizeof(c->remote));
    if (address->sa_family == AF_INET) {
        const struct sockaddr_in *a = (const struct sockaddr_in *)address;
        uint32_t ip = ntohl(a->sin_addr.s_addr);
        if (!ip || ip >= WCC_IPV4_RESERVED_START) {
            reject_once(c, WCC_REJECT_IPV4_RESERVED, "ipv4_reserved");
            return;
        }
        if (a->sin_addr.s_addr == c->local.s_addr) {
            reject_once(c, WCC_REJECT_SELF, "self_address");
            return;
        }
        if ((a->sin_addr.s_addr & c->mask.s_addr) != (c->local.s_addr & c->mask.s_addr)) {
            reject_once(c, WCC_REJECT_SUBNET, "outside_ap_subnet");
            return;
        }
        if ((a->sin_addr.s_addr | c->mask.s_addr) == UINT32_MAX) {
            reject_once(c, WCC_REJECT_BROADCAST, "broadcast");
            return;
        }
        memcpy(&c->remote, a, sizeof(*a));
        ((struct sockaddr_in *)&c->remote)->sin_port = c->port;
        c->remote_length = sizeof(*a);
    } else if (address->sa_family == AF_INET6 && c->has6) {
        const struct sockaddr_in6 *a = (const struct sockaddr_in6 *)address;
        struct sockaddr_in6 *target = (struct sockaddr_in6 *)&c->remote;
        if (!IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr)) {
            reject_once(c, WCC_REJECT_IPV6_SCOPE, "ipv6_not_linklocal");
            return;
        }
        if (!memcmp(&a->sin6_addr, &c->local6, sizeof(c->local6))) {
            reject_once(c, WCC_REJECT_SELF, "self_address");
            return;
        }
        memcpy(target, a, sizeof(*a));
        target->sin6_port = c->port;
        target->sin6_scope_id = c->index;
        c->remote_length = sizeof(*a);
    } else {
        reject_once(c, WCC_REJECT_FAMILY, "address_family_unavailable");
        return;
    }
    c->stage = WCC_ENDPOINT;
}
struct wcc_client *wcc_open(const struct cp_dnssd_api *api, uint32_t index, struct in_addr local,
                            const char *gate, const char *token, const char *device) {
    struct wcc_client *c = calloc(1, sizeof(*c));
    struct ifaddrs *all, *p;
    const char *reason = "arguments";
    int saved = 0;
    if (!c) {
        cp_log_printf("carplay_control=configuration_failed reason=allocate errno=%d\n", errno);
        return NULL;
    }
    c->fd = -1;
    c->api = *api;
    c->index = index;
    c->local = local;
    if (strlen(token) != WCC_TOKEN_BYTES ||
        strlen(gate) + sizeof(WCC_TARGET_SUFFIX) > sizeof(c->gate) ||
        !wcc_normalize_id((const unsigned char *)device, strlen(device), c->device))
        goto fail;
    snprintf(c->gate, sizeof(c->gate), "%s%s", gate, WCC_TARGET_SUFFIX);
    strcpy(c->token, token);
    if (getifaddrs(&all)) {
        reason = "getifaddrs";
        saved = errno;
        goto fail;
    }
    for (p = all; p; p = p->ifa_next) {
        if (!p->ifa_addr || if_nametoindex(p->ifa_name) != index)
            continue;
        if (p->ifa_addr->sa_family == AF_INET && p->ifa_netmask &&
            ((struct sockaddr_in *)p->ifa_addr)->sin_addr.s_addr == local.s_addr)
            c->mask = ((struct sockaddr_in *)p->ifa_netmask)->sin_addr;
        if (p->ifa_addr->sa_family == AF_INET6 &&
            IN6_IS_ADDR_LINKLOCAL(&((struct sockaddr_in6 *)p->ifa_addr)->sin6_addr)) {
            c->local6 = ((struct sockaddr_in6 *)p->ifa_addr)->sin6_addr;
            c->has6 = 1;
        }
    }
    freeifaddrs(all);
    if (!c->mask.s_addr) {
        reason = "ap_netmask_missing";
        goto fail;
    }
    return c;
fail:
    cp_log_printf("carplay_control=configuration_failed reason=%s errno=%d\n", reason, saved);
    free(c);
    return NULL;
}
static void endpoint_start(struct wcc_client *c) {
    char host[INET6_ADDRSTRLEN + 32];
    struct sockaddr_storage local;
    socklen_t length;
    int family = ((struct sockaddr *)&c->remote)->sa_family, rc, flags;
    memset(&local, 0, sizeof(local));
    if (family == AF_INET) {
        struct sockaddr_in *a = (struct sockaddr_in *)&local;
        a->sin_family = AF_INET;
        a->sin_addr = c->local;
        length = sizeof(*a);
        inet_ntop(AF_INET, &((struct sockaddr_in *)&c->remote)->sin_addr, host, sizeof(host));
    } else {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)&local;
        char ip[INET6_ADDRSTRLEN];
        a->sin6_family = AF_INET6;
        a->sin6_addr = c->local6;
        a->sin6_scope_id = c->index;
        length = sizeof(*a);
        inet_ntop(AF_INET6, &((struct sockaddr_in6 *)&c->remote)->sin6_addr, ip, sizeof(ip));
        snprintf(host, sizeof(host), "[%s]", ip);
    }
    rc = snprintf(c->request, sizeof(c->request),
                  "GET " WCC_CONNECT_PATH " HTTP/1.1\r\n"
                  "Host: %s:%u\r\nUser-Agent: AirPlay/" WI_SOURCE_VERSION "\r\n"
                  "AirPlay-Receiver-Device-ID: %s\r\nConnection: close\r\n\r\n",
                  host, ntohs(c->port), c->device);
    if (rc < 0 || rc >= (int)sizeof(c->request)) {
        failure(c, "format_request", 0, 0);
        return;
    }
    c->request_length = (size_t)rc;
    c->attempts++;
    c->fd = socket(family, SOCK_STREAM, 0);
    if (c->fd < 0 || c->fd >= FD_SETSIZE) {
        failure(c, c->fd < 0 ? "socket" : "socket_fd_limit", c->fd < 0 ? errno : 0, 0);
        return;
    }
    flags = fcntl(c->fd, F_GETFL);
    if (flags < 0 || fcntl(c->fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(c->fd, F_SETFD, FD_CLOEXEC) < 0) {
        failure(c, "socket_flags", errno, 0);
        return;
    }
    if (bind(c->fd, (struct sockaddr *)&local, length)) {
        failure(c, "bind", errno, 0);
        return;
    }
    rc = connect(c->fd, (struct sockaddr *)&c->remote, c->remote_length);
    if (rc && errno != EINPROGRESS) {
        failure(c, "connect", errno, 0);
        return;
    }
    c->stage = rc ? WCC_CONNECTING : WCC_SENDING;
    c->deadline = c->now + WCC_OPERATION_MS;
    cp_log_printf("carplay_control=connect_started attempt=%u\n", c->attempts);
}
void wcc_tick(struct wcc_client *c, int authorised, int available, int busy, uint64_t now) {
    unsigned i, expired;
    if (!c)
        return;
    c->now = now;
    if (!authorised) {
        if (c->authorised)
            pause_client(c, "authorization_revoked");
        else
            reset(c);
        c->accepted = c->attempts = c->authorised = 0;
        c->target[0] = 0;
        c->error = 0;
        c->retry_at = 0;
        c->rejection_bits = 0;
        c->target_reason = c->pause_reason = NULL;
        return;
    }
    if (!c->authorised)
        cp_log_puts("carplay_control=waiting_target_identity");
    c->authorised = 1;
    if (!available || busy || c->accepted ||
        (c->attempts >= WCC_MAX_ATTEMPTS && c->stage == WCC_IDLE)) {
        pause_client(c, !available    ? "dnssd_unavailable"
                        : busy        ? "airplay_busy_or_gate_closed"
                        : c->accepted ? "connect_already_accepted"
                                      : "attempt_limit");
        return;
    }
    c->pause_reason = NULL;
    if (c->cancelled) {
        operation_close(c);
        c->cancelled = 0;
    }
    expired = c->stage != WCC_IDLE && now >= c->deadline;
    if (c->error || expired) {
        cp_log_printf("carplay_control=retry error=%d timeout=%u stage=%s attempt=%u delay_ms=%u\n",
                      c->error, expired, stage_name(c->stage), c->attempts, WCC_RETRY_MS);
        reset(c);
        c->error = 0;
        c->retry_at = now + WCC_RETRY_MS;
    }
    if (now < c->retry_at)
        return;
    if (!c->target[0]) {
        if (!read_target(c))
            return;
        cp_log_puts("carplay_control=target_identity_ready");
    }
    if (!c->browse) {
        c->error =
            c->api.browse(&c->browse, 0, c->index, WCC_SERVICE_TYPE, "local.", browse_reply, c);
        if (c->error) {
            failure(c, "browse", 0, c->error);
            c->browse = NULL;
            return;
        }
        if (!descriptor(c, c->browse)) {
            failure(c, "browse_descriptor", errno, 0);
            return;
        }
        cp_log_puts("carplay_control=discovery_started");
    }
    if (c->stage == WCC_IDLE) {
        for (i = 0; i < WCC_MAX_CANDIDATES; i++)
            if (c->candidates[i].used && !c->candidates[i].tried)
                break;
        if (i == WCC_MAX_CANDIDATES)
            return;
        c->selected = i;
        c->candidates[i].tried = 1;
        c->deadline = now + WCC_OPERATION_MS;
        c->error = c->api.resolve(&c->resolve, 0, c->index, c->candidates[i].name, WCC_SERVICE_TYPE,
                                  "local.", resolve_reply, c);
        if (c->error) {
            failure(c, "resolve", 0, c->error);
            c->resolve = NULL;
            return;
        }
        if (!descriptor(c, c->resolve)) {
            failure(c, "resolve_descriptor", errno, 0);
            return;
        }
        c->stage = WCC_RESOLVING;
    }
    if (c->stage == WCC_ADDRESS && !c->address_ref) {
        release(c, &c->resolve);
        c->error = c->api.address(&c->address_ref, 0, c->index, CP_DNSSD_IPV4 | CP_DNSSD_IPV6,
                                  c->host, address_reply, c);
        if (c->error) {
            failure(c, "getaddrinfo", 0, c->error);
            c->address_ref = NULL;
            return;
        }
        if (!descriptor(c, c->address_ref))
            failure(c, "getaddrinfo_descriptor", errno, 0);
    }
    if (c->stage == WCC_ENDPOINT) {
        release(c, &c->address_ref);
        endpoint_start(c);
    }
}
void wcc_select(struct wcc_client *c, fd_set *rd, fd_set *wr, int *max) {
    DNSServiceRef refs[3];
    unsigned i;
    if (!c)
        return;
    refs[0] = c->browse;
    refs[1] = c->resolve;
    refs[2] = c->address_ref;
    for (i = 0; i < 3; i++)
        if (refs[i]) {
            int fd = c->api.socket_fd(refs[i]);
            if (fd < 0 || fd >= FD_SETSIZE) {
                if (!c->error)
                    failure(c, "dnssd_fd_limit", 0, 0);
                continue;
            }
            FD_SET(fd, rd);
            if (fd > *max)
                *max = fd;
        }
    if (c->fd >= 0 && c->fd < FD_SETSIZE) {
        FD_SET(c->fd, c->stage == WCC_READING ? rd : wr);
        if (c->fd > *max)
            *max = c->fd;
    }
}
void wcc_process(struct wcc_client *c, const fd_set *rd, const fd_set *wr, int busy) {
    DNSServiceRef refs[3];
    unsigned i;
    if (!c)
        return;
    if (busy) {
        if (c->browse || c->resolve || c->address_ref || c->fd >= 0)
            pause_client(c, "airplay_busy_or_gate_closed");
        else
            reset(c);
        return;
    }
    refs[0] = c->browse;
    refs[1] = c->resolve;
    refs[2] = c->address_ref;
    for (i = 0; i < 3 && !c->error; i++)
        if (refs[i]) {
            int fd = c->api.socket_fd(refs[i]);
            if (fd >= 0 && fd < FD_SETSIZE && FD_ISSET(fd, rd)) {
                int error = c->api.process(refs[i]);
                if (error)
                    failure(c,
                            i == 0   ? "browse_process"
                            : i == 1 ? "resolve_process"
                                     : "getaddrinfo_process",
                            0, error);
            }
        }
    if (c->error || c->cancelled || c->fd < 0)
        return;
    if (c->stage == WCC_CONNECTING && FD_ISSET(c->fd, wr)) {
        int error = 0;
        socklen_t n = sizeof(error);
        if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &error, &n) || error) {
            failure(c, "connect_completion", error ? error : errno, 0);
            return;
        }
        c->stage = WCC_SENDING;
    }
    if (c->stage == WCC_SENDING && FD_ISSET(c->fd, wr)) {
        ssize_t n = send(c->fd, c->request + c->sent, c->request_length - c->sent, 0);
        if (n > 0)
            c->sent += (size_t)n;
        else if (!n || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK))
            failure(c, "send", n < 0 ? errno : 0, 0);
        if (c->sent == c->request_length)
            c->stage = WCC_READING;
    }
    if (c->stage == WCC_READING && FD_ISSET(c->fd, rd)) {
        char *end;
        ssize_t n =
            recv(c->fd, c->response + c->received, sizeof(c->response) - 1 - c->received, 0);
        if (n <= 0) {
            if (!n || (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK))
                failure(c, !n ? "response_eof" : "recv", n < 0 ? errno : 0, 0);
            return;
        }
        c->received += (size_t)n;
        c->response[c->received] = 0;
        end = strstr(c->response, "\r\n");
        if (end) {
            unsigned status = 0;
            int valid =
                (size_t)(end - c->response) >= WCC_HTTP_PREFIX_BYTES + WCC_HTTP_STATUS_DIGITS &&
                (!memcmp(c->response, "HTTP/1.1 ", WCC_HTTP_PREFIX_BYTES) ||
                 !memcmp(c->response, "HTTP/1.0 ", WCC_HTTP_PREFIX_BYTES));
            for (i = 0; i < WCC_HTTP_STATUS_DIGITS && valid; i++) {
                unsigned ch = (unsigned char)c->response[WCC_HTTP_PREFIX_BYTES + i];
                if (ch < '0' || ch > '9')
                    valid = 0;
                else
                    status = status * 10 + ch - '0';
            }
            valid = valid && (c->response[WCC_HTTP_PREFIX_BYTES + WCC_HTTP_STATUS_DIGITS] == ' ' ||
                              c->response[WCC_HTTP_PREFIX_BYTES + WCC_HTTP_STATUS_DIGITS] == '\r');
            if (valid && status == WCC_HTTP_OK) {
                c->accepted = 1;
                cp_log_puts("carplay_control=connect_accepted session_ready=0");
                reset(c);
            } else {
                cp_log_printf("carplay_control=connect_rejected status=%u reason=%s attempt=%u\n",
                              status, valid ? "http_status" : "malformed_status", c->attempts);
                c->error = -1;
            }
        } else if (c->received == sizeof(c->response) - 1)
            failure(c, "response_status_too_long", 0, 0);
    }
}
void wcc_close(struct wcc_client *c) {
    if (c) {
        reset(c);
        free(c);
    }
}
