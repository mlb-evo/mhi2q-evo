#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../../session/io.h"
#include "../../session/engine.h"
#include "server.h"
#include "../../../common/async_log.h"
#include "ports.h"
#include "../../../common/carplay_video/receiver_ipc.h"
#include "../../airplay/clock.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
static void close_fd(int *fd) {
    if (*fd >= 0) {
        close(*fd);
    }
    *fd = -1;
}
static int flags(int fd) {
    int f = fcntl(fd, F_GETFL);
    if (f < 0 || fcntl(fd, F_SETFL, f | O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        return 0;
    }
#ifdef SO_NOSIGPIPE
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one))) {
        return 0;
    }
#endif
    return 1;
}
static int would_block(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
void usb_airplay_server_init(struct usb_airplay_server *s) {
    memset(s, 0, sizeof(*s));
    usb_airplay_control_init(&s->control);
    usb_airplay_session_init(&s->session);
    s->control.session = &s->session.core;
    s->listener = s->connection = s->event_listener = s->event_connection = s->timing = -1;
}
static struct usb_airplay_control_owner owner(const struct usb_airplay_server *s, unsigned ready) {
    struct usb_airplay_control_owner o = {s->usb_epoch, s->next_control_epoch, ready};
    return o;
}
void usb_airplay_server_stop(struct usb_airplay_server *s, uint64_t now) {
    usb_airplay_session_stop(&s->session);
    usb_airplay_mdns_stop(&s->mdns, now);
    s->usb_bound = 0;
    close_fd(&s->listener);
    close_fd(&s->connection);
    close_fd(&s->event_listener);
    close_fd(&s->event_connection);
    close_fd(&s->timing);
    s->active = s->resources = 0;
    mss_wipe(&s->writer, sizeof(s->writer));
    usb_airplay_control_stop(&s->control, now);
}
int usb_airplay_server_reap(struct usb_airplay_server *s, uint64_t now) {
    unsigned mdns_reaped = usb_airplay_mdns_reap(&s->mdns, now);
    usb_airplay_control_poll(&s->control, owner(s, 0), now);
    return usb_airplay_audio_reap(&s->session.audio, now) && mdns_reaped &&
           s->control.state == WIRED_CONTROL_DETACHED && !s->control.security.client.pid;
}
static int failed(struct usb_airplay_server *s, const char *stage, int error, uint64_t now) {
    s->error = error ? error : EIO;
    cp_log_printf("wired_server=failed stage=%s errno=%d\n", stage, s->error);
    usb_airplay_server_stop(s, now);
    return 0;
}
static int bind_socket(struct usb_airplay_server *s, int udp, unsigned requested, unsigned *port) {
    struct sockaddr_in6 address = s->local;
    address.sin6_port = htons((uint16_t)requested);
    int fd = socket(AF_INET6, udp ? SOCK_DGRAM : SOCK_STREAM, 0), one = 1;
    if (fd < 0) {
        return -1;
    }
    if (!flags(fd) || setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one)) ||
        (!udp && setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one))) ||
        bind(fd, (struct sockaddr *)&address, sizeof(address)) ||
        (!udp && listen(fd, WIRED_SERVER_BACKLOG))) {
        close(fd);
        return -1;
    }
    socklen_t size = sizeof(address);
    if (getsockname(fd, (struct sockaddr *)&address, &size) || size != sizeof(address)) {
        close(fd);
        return -1;
    }
    *port = ntohs(address.sin6_port);
    return fd;
}
int usb_airplay_server_open(struct usb_airplay_server *s, const struct sockaddr_in6 *address,
                            unsigned port, uint64_t epoch, unsigned ready, const char *helper) {
    if (s->active || s->control.state != WIRED_CONTROL_DETACHED) {
        errno = EBUSY;
        return 0;
    }
    if (!address || address->sin6_family != AF_INET6 || !epoch || !ready || !helper ||
        port > UINT16_MAX || IN6_IS_ADDR_UNSPECIFIED(&address->sin6_addr) ||
        IN6_IS_ADDR_MULTICAST(&address->sin6_addr)) {
        errno = EINVAL;
        return 0;
    }
    s->local = *address;
    s->helper = helper;
    s->usb_epoch = epoch;
    s->listener = bind_socket(s, 0, port, &s->port);
    if (s->listener < 0) {
        return failed(s, "listen", errno, 0);
    }
    s->active = 1;
    s->error = 0;
    cp_log_printf(
        "wired_server=listening family=ipv6 port=%u discovery=not_published media_ready=0\n",
        s->port);
    return 1;
}
static int usb_interface(struct sockaddr_in6 *selected, unsigned char mac[WI_MAC_BYTES]) {
    struct ifaddrs *all = NULL;
    unsigned found = 0, mac_found = 0;
    unsigned index = if_nametoindex(WIRED_USB_INTERFACE);
    if (!index) {
        errno = ENODEV;
        return 0;
    }
    if (getifaddrs(&all)) {
        return 0;
    }
    for (struct ifaddrs *p = all; p; p = p->ifa_next) {
        if (!p->ifa_name || strcmp(p->ifa_name, WIRED_USB_INTERFACE) || !(p->ifa_flags & IFF_UP) ||
            !p->ifa_addr || p->ifa_addr->sa_family != AF_INET6) {
            continue;
        }
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)p->ifa_addr;
        if (!IN6_IS_ADDR_LINKLOCAL(&a->sin6_addr)) {
            continue;
        }
        *selected = *a;
        selected->sin6_scope_id = index;
        found++;
        break;
    }
    for (struct ifaddrs *p = all; p; p = p->ifa_next) {
        if (!p->ifa_name || strcmp(p->ifa_name, WIRED_USB_INTERFACE) || !p->ifa_addr ||
            p->ifa_addr->sa_family != AF_LINK) {
            continue;
        }
        const struct sockaddr_dl *link = (const struct sockaddr_dl *)p->ifa_addr;
        if (link->sdl_index != index || link->sdl_alen != WI_MAC_BYTES ||
            link->sdl_len <
                offsetof(struct sockaddr_dl, sdl_data) + (size_t)link->sdl_nlen + WI_MAC_BYTES ||
            (mac_found && memcmp(mac, LLADDR(link), WI_MAC_BYTES))) {
            found = 0;
            break;
        }
        memcpy(mac, LLADDR(link), WI_MAC_BYTES);
        mac_found = 1;
    }
    freeifaddrs(all);
    if (!found || !mac_found) {
        errno = EADDRNOTAVAIL;
        return 0;
    }
    return 1;
}
int usb_airplay_server_open_carplay0(struct usb_airplay_server *s, uint64_t epoch,
                                     const char *helper) {
    struct sockaddr_in6 address;
    unsigned char mac[WI_MAC_BYTES];
    struct carplay_info_device info;
    if (!usb_interface(&address, mac)) {
        return 0;
    }
    if (!carplay_info_device_init(&info, mac)) {
        errno = EINVAL;
        return 0;
    }
    if (!usb_airplay_server_open(s, &address, WIRED_USB_CONTROL_PORT, epoch, 1, helper)) {
        return 0;
    }
    s->info = info;
    s->usb_bound = 1;
    if (!usb_airplay_mdns_open(&s->mdns, WIRED_MDNS_LIBRARY, &address, s->port, &info)) {
        return failed(s, "discovery_open", errno, 0);
    }
    return 1;
}
static int same_peer(const struct usb_airplay_server *s, const struct sockaddr_in6 *p) {
    return p->sin6_family == AF_INET6 &&
           !memcmp(&p->sin6_addr, &s->peer.sin6_addr, sizeof(p->sin6_addr)) &&
           (!IN6_IS_ADDR_LINKLOCAL(&p->sin6_addr) || p->sin6_scope_id == s->peer.sin6_scope_id);
}
static int resources(struct usb_airplay_server *s, uint64_t now) {
    if (!airplay_clock_init(&s->clock)) {
        return failed(s, "timing_clock", errno, now);
    }
    s->session.clock = &s->clock;
    if (s->control.security.state != WIRED_SECURITY_KEY_READY ||
        !usb_airplay_settings_configure(&s->session.settings, &s->local, &s->peer, s->usb_epoch,
                                        s->next_control_epoch)) {
        return failed(s, "settings_owner", ESTALE, now);
    }
    s->timing_request_at = 0;
    s->timing_synced_logged = 0;
    s->event_listener = bind_socket(s, 0, CP_WIRED_EVENT_PORT, &s->event_port);
    s->timing = bind_socket(s, 1, CP_WIRED_TIMING_PORT, &s->timing_port);
    if (s->event_listener < 0 || s->timing < 0) {
        return failed(s, "resources", errno, now);
    }
    unsigned keys[WIRED_SETUP_RESPONSE_FIELDS], values[WIRED_SETUP_RESPONSE_FIELDS];
    bp_init(&s->writer);
    keys[0] = (unsigned)bp_text(&s->writer, WIRED_SETUP_EVENT_PORT);
    values[0] = (unsigned)bp_int(&s->writer, s->event_port);
    keys[1] = (unsigned)bp_text(&s->writer, WIRED_CONTROL_FIELD_TIMING_PORT);
    values[1] = (unsigned)bp_int(&s->writer, s->timing_port);
    keys[2] = (unsigned)bp_text(&s->writer, WIRED_SETUP_ENABLED_FEATURES);
    unsigned enabled[4], enabled_count = 0;
    if (s->control.alt_screen && cv_client_ready(0)) {
        enabled[enabled_count++] = (unsigned)bp_text(&s->writer, CP_SCREEN_FEATURE_ALT);
        if (s->control.view_areas) {
            enabled[enabled_count++] = (unsigned)bp_text(&s->writer, CP_SCREEN_FEATURE_VIEWS);
        }
    } else {
        s->control.alt_screen = s->control.view_areas = 0;
    }
    s->session.core.view_areas = s->control.view_areas;
    if (s->control.main_buffered) {
        enabled[enabled_count++] = (unsigned)bp_text(&s->writer, WI_SESSION_FEATURE_MAIN_BUFFERED);
    }
    /* Echoed only when proposed (an unproposed echo fails activation). */
    s->session.core.playback.negotiated = s->control.video_playback;
    if (s->control.video_playback) {
        enabled[enabled_count++] = (unsigned)bp_text(&s->writer, AP_PLAYBACK_FEATURE);
    }
    cp_log_printf("wired_setup_enabled_features altScreen=%u viewAreas=%u mainBuffered=%u "
                  "videoPlayback=%u\n",
                  s->control.alt_screen, s->control.view_areas, s->control.main_buffered,
                  s->control.video_playback);
    values[2] = (unsigned)bp_array(&s->writer, enabled, enabled_count);
    int root = bp_object(&s->writer, keys, values, WIRED_SETUP_RESPONSE_FIELDS);
    size_t n;
    if (root < 0 || !bp_finish(&s->writer, (unsigned)root, &n) ||
        !usb_airplay_control_setup_response(&s->control, owner(s, 1), s->writer.bytes, n, now)) {
        return failed(s, "setup_response", EINVAL, now);
    }
    mss_wipe(&s->writer, sizeof(s->writer));
    s->resources = 1;
    cp_log_printf("wired_server=resources event_port=%u timing_port=%u media_ready=0\n",
                  s->event_port, s->timing_port);
    return 1;
}
/* Diagnostic policy: the first timing packets, then every 16th reply. */
#define WIRED_TIMING_LOGS 4u
#define WIRED_TIMING_LOG_INTERVAL 16u
/* A refused datagram (ICMP unreachable reported on the socket) or a transient
 * send failure does not end the session; the next interval retries. */
static int timing_soft_error(void) {
    return would_block() || errno == ECONNREFUSED || errno == EHOSTUNREACH ||
           errno == ENETUNREACH || errno == ENOBUFS;
}
/* The phone names its timing port in the session SETUP and does not query
 * ours (2026-12-03 USB capture: no request reached port 6020 in a whole
 * session). As on WLAN, the receiver is the NTP client: without it the clock
 * stays on the HU realtime base (1970 on the capture), so anchor replies and
 * feedback timestamps were decades away from the phone's time base. */
static int timing_request(struct usb_airplay_server *s, uint64_t now) {
    unsigned char p[AP_TIME_TIMING_BYTES];
    if (!s->control.timing_port || now < s->timing_request_at ||
        !airplay_clock_timing_request(&s->clock, p, airplay_clock_now_ns())) {
        return 1;
    }
    s->timing_request_at = now + AP_CLOCK_REQUEST_INTERVAL_MS;
    struct sockaddr_in6 peer = s->peer;
    peer.sin6_port = htons(s->control.timing_port);
    ssize_t n = sendto(s->timing, p, sizeof(p), 0, (struct sockaddr *)&peer, sizeof(peer));
    if (n == (ssize_t)sizeof(p)) {
        s->clock.pending_valid = 1;
        if (++s->timing_requests <= WIRED_TIMING_LOGS) {
            cp_log_printf("wired_timing requests=%u port=%u now_ms=%llu\n", s->timing_requests,
                          (unsigned)s->control.timing_port, (unsigned long long)now);
        }
        return 1;
    }
    if (n >= 0 || timing_soft_error()) {
        if (++s->timing_send_errors <= WIRED_TIMING_LOGS) {
            cp_log_printf("wired_timing request_failed=%u errno=%d\n", s->timing_send_errors,
                          n < 0 ? errno : EIO);
        }
        return 1;
    }
    return failed(s, "timing_request", errno, now);
}
static int timing_tick(struct usb_airplay_server *s, uint64_t now) {
    unsigned char p[AP_TIME_TIMING_BYTES + 1];
    struct sockaddr_in6 peer;
    socklen_t size = sizeof(peer);
    if (!timing_request(s, now)) {
        return 0;
    }
    ssize_t n = recvfrom(s->timing, p, sizeof(p), 0, (struct sockaddr *)&peer, &size);
    if (n < 0) {
        return timing_soft_error() ? 1 : failed(s, "timing_read", errno, now);
    }
    unsigned type = airplay_clock_timing_type(p, (size_t)n);
    const char *drop = size != sizeof(peer) || !same_peer(s, &peer) ? "peer"
                       : s->control.timing_port && ntohs(peer.sin6_port) != s->control.timing_port
                           ? "port"
                       : !type                                                      ? "type"
                       : type == AP_TIME_TIMING_RESPONSE && !s->control.timing_port ? "unsolicited"
                                                                                    : NULL;
    if (drop) {
        if (++s->timing_dropped <= WIRED_TIMING_LOGS) {
            cp_log_printf("wired_timing dropped=%u reason=%s source_port=%u expected_port=%u "
                          "bytes=%ld\n",
                          s->timing_dropped, drop, (unsigned)ntohs(peer.sin6_port),
                          (unsigned)s->control.timing_port, (long)n);
        }
        return 1;
    }
    if (type == AP_TIME_TIMING_RESPONSE) {
        unsigned synced = s->clock.synced;
        airplay_clock_adjust(&s->clock, p, airplay_clock_now_ns());
        unsigned first_sync = s->clock.synced && !synced && !s->timing_synced_logged;
        s->timing_synced_logged |= first_sync;
        if (++s->timing_responses <= WIRED_TIMING_LOGS || first_sync) {
            cp_log_printf("wired_timing responses=%u synced=%u now_ms=%llu\n", s->timing_responses,
                          s->clock.synced, (unsigned long long)now);
        }
        return 1;
    }
    if (!airplay_clock_timing_reply(&s->clock, p, airplay_clock_now_ns())) {
        return failed(s, "timing_clock", EIO, now);
    }
    if (++s->timing_replies <= WIRED_TIMING_LOGS ||
        !(s->timing_replies % WIRED_TIMING_LOG_INTERVAL)) {
        cp_log_printf("wired_timing replies=%u now_ms=%llu\n", s->timing_replies,
                      (unsigned long long)now);
    }
    n = sendto(s->timing, p, AP_TIME_TIMING_BYTES, 0, (struct sockaddr *)&peer, size);
    return n == AP_TIME_TIMING_BYTES || (n < 0 && timing_soft_error())
               ? 1
               : failed(s, "timing_write", errno, now);
}
static int session_drained(void *context) {
    const struct usb_airplay_server *s = context;
    return s->control.state == WIRED_CONTROL_READY && !cp_channel_pending(&s->control.channel);
}
static uint64_t session_now(void *context) {
    (void)context;
    return airplay_clock_now_ms();
}
static int control_open(const struct usb_airplay_server *s) {
    enum usb_airplay_control_state state = s->control.state;
    return s->connection >= 0 && s->info.device[0] && state != WIRED_CONTROL_DETACHED &&
           state != WIRED_CONTROL_STOPPING && state != WIRED_CONTROL_FAILED;
}
int usb_airplay_server_configure(struct usb_airplay_server *s,
                                 const struct dm_configuration *config, uint64_t generation,
                                 uint64_t now) {
    if (generation == s->configuration_generation) {
        return 1;
    }
    s->configuration = *config;
    s->configuration_generation = generation;
    if (control_open(s) &&
        !usb_airplay_control_configure(&s->control, owner(s, 1), config, generation, now)) {
        return failed(s, "control_profile", EINVAL, now);
    }
    return 1;
}
int usb_airplay_server_tick(struct usb_airplay_server *s, uint64_t epoch, unsigned ready,
                            uint64_t now) {
    if (!s->active) {
        return 0;
    }
    if (!ready || epoch != s->usb_epoch) {
        return failed(s, "usb_owner", ESTALE, now);
    }
    s->session.core.playback.allowed =
        s->session.platform.playback_allowed
            ? !!s->session.platform.playback_allowed(s->session.platform.context)
            : 0;
    if (s->usb_bound) {
        struct sockaddr_in6 local;
        unsigned char mac[WI_MAC_BYTES];
        struct carplay_info_device info;
        if (!usb_interface(&local, mac) || !carplay_info_device_init(&info, mac) ||
            local.sin6_scope_id != s->local.sin6_scope_id ||
            memcmp(&local.sin6_addr, &s->local.sin6_addr, sizeof(local.sin6_addr)) ||
            strcmp(info.device, s->info.device)) {
            return failed(s, "usb_interface_changed", ESTALE, now);
        }
        if (!usb_airplay_mdns_tick(&s->mdns, now)) {
            return failed(s, "discovery", EIO, now);
        }
    }
    struct sockaddr_in6 peer;
    socklen_t size = sizeof(peer);
    int fd = accept(s->listener, (struct sockaddr *)&peer, &size);
    if (fd >= 0) {
        if (s->connection >= 0) {
            close(fd);
        } else if (size != sizeof(peer) || !flags(fd) || s->next_control_epoch == UINT64_MAX) {
            close(fd);
            return failed(s, "accept", EINVAL, now);
        } else {
            s->peer = peer;
            s->connection = fd;
            s->next_control_epoch++;
            if (!usb_airplay_control_open(&s->control, s->helper, owner(s, 1), now)) {
                return failed(s, "control_open", errno, now);
            }
            if (s->info.device[0] &&
                (!usb_airplay_control_set_device(&s->control, owner(s, 1), &s->info,
                                                 &s->configuration, now) ||
                 !usb_airplay_control_configure(&s->control, owner(s, 1), &s->configuration,
                                                s->configuration_generation, now))) {
                return failed(s, "control_profile", EINVAL, now);
            }
            cp_log_puts("wired_server=control_connected");
        }
    } else if (!would_block()) {
        return failed(s, "accept", errno, now);
    }
    if (s->connection < 0) {
        return 1;
    }
    usb_airplay_settings_tick(&s->session.settings, s->usb_epoch, s->next_control_epoch);
    s->session.core.settings.opened = s->session.settings.active;
    if (!usb_airplay_audio_tick(&s->session.audio, now)) {
        return failed(s, "audio_tick", EIO, now);
    }
    /* Every complete pipelined request is handled this tick; a request lent
     * to the session layer is answered before the next one is parsed. */
    unsigned lent;
    do {
        if (!usb_airplay_control_poll(&s->control, owner(s, 1), now)) {
            return failed(s, "control", s->control.error, now);
        }
        if (s->control.state == WIRED_CONTROL_SETUP_PREPARED && !s->resources &&
            !resources(s, now)) {
            return 0;
        }
        lent = s->control.state == WIRED_CONTROL_SESSION_PENDING;
        if (!usb_airplay_session_request(&s->session, &s->control, owner(s, 1), &s->local, &s->peer,
                                         &s->writer, now)) {
            return failed(s, "session_request", EPROTO, now);
        }
    } while (lent && s->control.state != WIRED_CONTROL_SESSION_PENDING &&
             !cp_phase_finishing(s->session.core.lifetime.phase));
    const unsigned char *tx;
    size_t n;
    if (usb_airplay_control_tx(&s->control, owner(s, 1), now, &tx, &n)) {
        int send_flags = 0;
#ifdef MSG_NOSIGNAL
        send_flags = MSG_NOSIGNAL;
#endif
        size_t sent;
        int error;
        enum cp_io io = cp_io_send(s->connection, tx, n, send_flags, &sent, &error);
        if (io == CP_IO_DONE) {
            if (!usb_airplay_control_sent(&s->control, owner(s, 1), sent, now)) {
                return failed(s, "control_write_state", EIO, now);
            }
            (void)cp_session_control_written(&s->session.core, &s->control.channel, now);
        } else if (io != CP_IO_AGAIN) {
            return failed(s, "control_write", error, now);
        }
    }
    /* After a whole TEARDOWN the reply drains (bounded) before media closes. */
    enum cp_session_drain_result drain =
        cp_session_drain(&s->session.core.lifetime, session_drained, session_now, s);
    if (drain == CP_SESSION_DRAINED || drain == CP_SESSION_DRAIN_TIMEOUT) {
        cp_log_printf("wired_teardown scope=session reason=%s result=closed\n",
                      drain == CP_SESSION_DRAINED ? "response_sent" : "response_drain_timeout");
        s->ended = 1;
        usb_airplay_server_stop(s, now);
        return 1;
    }
    unsigned char input[WIRED_SERVER_IO_BYTES];
    size_t got;
    int read_error;
    enum cp_io in = cp_io_recv(s->connection, input, sizeof(input), &got, &read_error);
    if (in == CP_IO_DONE) {
        int okay = usb_airplay_control_feed(&s->control, owner(s, 1), input, got, now);
        mss_wipe(input, sizeof(input));
        if (!okay) {
            return failed(s, "control_input", s->control.error, now);
        }
    } else if (in != CP_IO_AGAIN) {
        return failed(s, "control_read", in == CP_IO_ERROR ? read_error : ECONNRESET, now);
    }
    if (s->resources) {
        size = sizeof(peer);
        fd = accept(s->event_listener, (struct sockaddr *)&peer, &size);
        if (fd >= 0) {
            if (size != sizeof(peer) || !same_peer(s, &peer) || s->event_connection >= 0) {
                close(fd);
            } else if (!flags(fd)) {
                close(fd);
                return failed(s, "event_accept", errno, now);
            } else {
                s->event_connection = fd;
            }
        } else if (!would_block()) {
            return failed(s, "event_accept", errno, now);
        }
        if (!usb_airplay_session_tick(&s->session, &s->control, s->event_connection, &s->writer,
                                      now)) {
            return failed(s, "session_event", EPROTO, now);
        }
        if (!timing_tick(s, now)) {
            return 0;
        }
    }
    if (s->control.state == WIRED_CONTROL_READY) {
        if (!s->ready_logged) {
            s->ready_logged = 1;
            cp_log_puts("wired_server=initial_setup_queued media_ready=0");
        }
    }
    return 1;
}
