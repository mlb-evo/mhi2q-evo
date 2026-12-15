#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "settings.h"
#include "ports.h"
#include "../../airplay/http.h"
#include "../../session/io.h"
#include "../../../common/async_log.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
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
void usb_airplay_settings_init(struct usb_airplay_settings *s) {
    memset(s, 0, sizeof(*s));
    s->listener = s->fd = -1;
}
void usb_airplay_settings_close(struct usb_airplay_settings *s) {
    close_fd(&s->listener);
    close_fd(&s->fd);
    ap_settings_packages_clear(&s->packages);
    memset(s->tx, 0, sizeof(s->tx));
    s->active = s->port = s->tx_used = s->tx_sent = 0;
}
void usb_airplay_settings_stop(struct usb_airplay_settings *s) {
    usb_airplay_settings_close(s);
    usb_airplay_settings_init(s);
}
int usb_airplay_settings_configure(struct usb_airplay_settings *s, const struct sockaddr_in6 *local,
                                   const struct sockaddr_in6 *peer, uint64_t usb,
                                   uint64_t control) {
    if (s->active || !local || !peer || !usb || !control || local->sin6_family != AF_INET6 ||
        peer->sin6_family != AF_INET6 || IN6_IS_ADDR_UNSPECIFIED(&local->sin6_addr) ||
        IN6_IS_ADDR_MULTICAST(&local->sin6_addr) || IN6_IS_ADDR_UNSPECIFIED(&peer->sin6_addr) ||
        IN6_IS_ADDR_MULTICAST(&peer->sin6_addr)) {
        return 0;
    }
    s->local = *local;
    s->peer = *peer;
    s->usb_epoch = usb;
    s->control_epoch = control;
    s->configured = 1;
    return 1;
}
unsigned usb_airplay_settings_open(struct usb_airplay_settings *s,
                                   const struct ap_setup_descriptor *d,
                                   struct setup_stream *stream) {
    if (!s->configured) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    if (s->active) {
        return AP_HTTP_RESPONSE_INVALID_STATE;
    }
    if (!d->dictionary_valid || ap_setup_data_kind(d) != AP_SETUP_DATA_SETTINGS ||
        !d->seed.integer || (d->id.present && !d->id.integer) ||
        (d->wants_dedicated_socket.present && !d->wants_dedicated_socket.valid)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    struct sockaddr_in6 address = s->local;
    address.sin6_port = htons(CP_WIRED_SETTINGS_PORT);
    int one = 1;
    s->listener = socket(AF_INET6, SOCK_STREAM, 0);
    if (s->listener < 0) {
        goto failed;
    }
    if (!flags(s->listener) ||
        setsockopt(s->listener, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one)) ||
        setsockopt(s->listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) ||
        bind(s->listener, (struct sockaddr *)&address, sizeof(address)) ||
        listen(s->listener, USB_SETTINGS_LISTEN_BACKLOG)) {
        goto failed;
    }
    socklen_t size = sizeof(address);
    if (getsockname(s->listener, (struct sockaddr *)&address, &size) || size != sizeof(address)) {
        goto failed;
    }
    s->port = ntohs(address.sin6_port);
    ap_settings_packages_init(&s->packages);
    s->active = 1;
    stream->type = RX_STREAM_DATA;
    stream->seed = d->seed.value;
    stream->id = d->id.value;
    stream->connection_id_present = d->id.present;
    stream->data_port = s->port;
    cp_log_printf("wired_settings=listening port=%u records=none authentication=mfi_sap\n",
                  s->port);
    return AP_HTTP_RESPONSE_OK;
failed:
    cp_log_printf("wired_settings=closed reason=listen errno=%d\n", errno);
    usb_airplay_settings_close(s);
    return AP_HTTP_RESPONSE_UNAVAILABLE;
}
static int output(void *owner, const unsigned char *p, size_t n) {
    struct usb_airplay_settings *s = owner;
    return cp_io_append(s->tx, sizeof(s->tx), &s->tx_used, &s->tx_sent, p, n);
}
static int same_peer(const struct usb_airplay_settings *s, const struct sockaddr_in6 *peer) {
    return peer->sin6_family == AF_INET6 &&
           !memcmp(&peer->sin6_addr, &s->peer.sin6_addr, sizeof(peer->sin6_addr)) &&
           (!IN6_IS_ADDR_LINKLOCAL(&peer->sin6_addr) ||
            peer->sin6_scope_id == s->peer.sin6_scope_id);
}
void usb_airplay_settings_tick(struct usb_airplay_settings *s, uint64_t usb, uint64_t control) {
    if (!s->configured) {
        return;
    }
    if (usb != s->usb_epoch || control != s->control_epoch) {
        cp_log_puts("wired_settings=closed reason=owner_changed");
        usb_airplay_settings_stop(s);
        return;
    }
    if (!s->active) {
        return;
    }
    if (s->listener >= 0) {
        struct sockaddr_in6 peer;
        socklen_t size = sizeof(peer);
        int fd = accept(s->listener, (struct sockaddr *)&peer, &size);
        if (fd >= 0) {
            if (size != sizeof(peer) || !same_peer(s, &peer)) {
                close(fd);
                cp_log_puts("wired_settings=peer_rejected");
            } else if (!flags(fd)) {
                close(fd);
                goto failed;
            } else {
                s->fd = fd;
                close_fd(&s->listener);
                cp_log_puts("wired_settings=connected");
            }
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            goto failed;
        }
    }
    if (s->fd < 0) {
        return;
    }
    /* Drain output before more input. Backpressure applies only to settings. */
    if (s->tx_used > s->tx_sent) {
        size_t sent;
        int error;
        enum cp_io result = cp_io_send(s->fd, s->tx + s->tx_sent, s->tx_used - s->tx_sent,
                                       MSG_NOSIGNAL, &sent, &error);
        if (result == CP_IO_DONE) {
            s->tx_sent += sent;
            if (s->tx_sent == s->tx_used) {
                s->tx_sent = s->tx_used = 0;
            }
        } else if (result != CP_IO_AGAIN) {
            goto failed;
        }
        if (s->tx_used > s->tx_sent) {
            return;
        }
    }
    unsigned char input[USB_SETTINGS_IO_BYTES];
    size_t got;
    int error;
    enum cp_io result = cp_io_recv(s->fd, input, sizeof(input), &got, &error);
    if (result == CP_IO_DONE) {
        int okay = ap_settings_packages_feed(&s->packages, input, got, output, s);
        memset(input, 0, sizeof(input));
        if (!okay) {
            goto failed;
        }
    } else if (result == CP_IO_CLOSED) {
        cp_log_printf("wired_settings=closed reason=eof complete=%u\n",
                      ap_settings_packages_complete(&s->packages));
        usb_airplay_settings_close(s);
    } else if (result != CP_IO_AGAIN) {
        goto failed;
    }
    return;
failed:
    cp_log_puts("wired_settings=closed reason=framing_queue_or_io");
    usb_airplay_settings_close(s);
}
