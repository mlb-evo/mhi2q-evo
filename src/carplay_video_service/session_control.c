#include "session_control.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
/* sscanf conversions in a complete CPMAP5 / CPMAP6 record (a trailing extra field fails). */
enum { VS_ZOOM_RECORD_FIELDS = 6, VS_SELECTION_RECORD_FIELDS = VS_ZOOM_RECORD_FIELDS + 1 };
static int set_nonblocking(int fd) {
    int f = fcntl(fd, F_GETFL, 0);
    return f < 0 || fcntl(fd, F_SETFL, f | O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0
               ? -1
               : 0;
}
static void disconnect_client(VSSessionControl *c) {
    if (c->client >= 0) {
        close(c->client);
    }
    c->client = -1;
    c->connected = 0;
    c->menu = 0;
    c->used = 0;
}
int vs_session_control_open(VSSessionControl *c) {
    memset(c, 0, sizeof(*c));
    c->client = c->listener = -1;
    c->cluster_map = CV_MAP_CLUSTER_CARPLAY;
    c->listener = socket(AF_INET, SOCK_STREAM, 0);
    if (c->listener < 0) {
        return -1;
    }
    int one = 1;
    setsockopt(c->listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(VS_SESSION_CONTROL_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (set_nonblocking(c->listener) || bind(c->listener, (struct sockaddr *)&a, sizeof(a)) ||
        listen(c->listener, 1)) {
        vs_session_control_close(c);
        return -1;
    }
    return 0;
}
int vs_session_control_poll(VSSessionControl *c, double now) {
    if (c->client < 0) {
        c->client = accept(c->listener, NULL, NULL);
        if (c->client >= 0) {
            if (set_nonblocking(c->client)) {
                disconnect_client(c);
            } else {
                c->seen = now;
            }
        }
    }
    /* Bounded parsing; connection state is independent of decoded frames. */
    for (unsigned n = 0; c->client >= 0 && n < 256; ++n) {
        char b;
        ssize_t got = recv(c->client, &b, 1, 0);
        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            break;
        }
        if (got != 1 || c->used >= sizeof(c->data) - 1) {
            disconnect_client(c);
            break;
        }
        if (b != '\n') {
            c->data[c->used++] = b;
            continue;
        }
        c->data[c->used] = 0;
        char token[65], extra;
        int connected, view, menu = 0, cluster_map = CV_MAP_CLUSTER_CARPLAY;
        int selection_status =
            !strncmp(c->data, CV_MAP_SELECTION_PREFIX " ", sizeof(CV_MAP_SELECTION_PREFIX));
        int zoom_status = selection_status ||
                          !strncmp(c->data, CV_MAP_ZOOM_PREFIX " ", sizeof(CV_MAP_ZOOM_PREFIX));
        int main_status = !strncmp(c->data, CV_MAP_MAIN_PREFIX " ", sizeof(CV_MAP_MAIN_PREFIX));
        const char *record = c->data;
        if (selection_status) {
            record += sizeof(CV_MAP_SELECTION_PREFIX);
        } else if (zoom_status) {
            record += sizeof(CV_MAP_ZOOM_PREFIX);
        } else if (main_status) {
            record += sizeof(CV_MAP_MAIN_PREFIX);
        } else if (!strncmp(record, CV_MAP_PREFIX " ", sizeof(CV_MAP_PREFIX))) {
            record += sizeof(CV_MAP_PREFIX);
        } else {
            disconnect_client(c);
            break;
        }
        unsigned long long epoch = 0;
        int steps = 0;
        if (zoom_status) {
            char epoch_text[CV_MAP_EPOCH_TEXT_BYTES];
            int fields, expected_fields;
            if (selection_status) {
                expected_fields = VS_SELECTION_RECORD_FIELDS;
                fields = sscanf(record, "%64s %d %d %d %d " CV_MAP_EPOCH_SCAN " %d %c", token,
                                &connected, &view, &menu, &cluster_map, epoch_text, &steps, &extra);
            } else {
                expected_fields = VS_ZOOM_RECORD_FIELDS;
                fields = sscanf(record, "%64s %d %d %d " CV_MAP_EPOCH_SCAN " %d %c", token,
                                &connected, &view, &menu, epoch_text, &steps, &extra);
            }
            errno = 0;
            if (fields == expected_fields) {
                epoch = strtoull(epoch_text, NULL, 10);
            }
            if (fields != expected_fields || errno || !vp_token_valid(token) ||
                (cluster_map != CV_MAP_CLUSTER_STOCK && cluster_map != CV_MAP_CLUSTER_CARPLAY) ||
                (connected != 0 && connected != 1) || view < 0 ||
                (unsigned)view > CV_VIEW_CLASSIC || (menu != 0 && menu != 1) ||
                steps < -CV_MAP_ZOOM_MAX_STEPS || steps > CV_MAP_ZOOM_MAX_STEPS) {
                disconnect_client(c);
                break;
            }
        }
        int fields = sscanf(record, "%64s %d %d %d %c", token, &connected, &view, &menu, &extra);
        /* Optional explicit menu state; old three-field clients remain supported. */
        if (!zoom_status && ((fields != 3 && fields != 4) ||
                             (fields == 3 && sscanf(record, "%64s %d %d %c", token, &connected,
                                                    &view, &extra) != 3) ||
                             (menu != 0 && menu != 1) || !vp_token_valid(token) ||
                             (connected != 0 && connected != 1) || (view < 0 || view > 2))) {
            disconnect_client(c);
            break;
        }
        if (zoom_status && steps && c->video_active && epoch && epoch == c->video_epoch &&
            c->zoom && !strcmp(c->intent.token, token)) {
            c->zoom(c->zoom_context, (uint64_t)epoch, steps);
        }
        strcpy(c->intent.token, token);
        c->cluster_map = cluster_map;
        c->connected = connected;
        c->view = view;
        c->menu = connected ? menu : 0;
        c->seen = now;
        c->used = 0;
        /* Bounded nonblocking reply; a short write retires the client. */
        char reply = (c->video_active && (c->connected || c->splash_active)) ? CV_MAP_VIDEO_ACTIVE
                     : (c->connected || c->splash_active)                    ? CV_MAP_PRESENTATION
                                                                             : CV_MAP_ACK;
        if ((main_status || zoom_status) && c->main_active) {
            reply = reply == CV_MAP_VIDEO_ACTIVE   ? CV_MAP_MAIN_VIDEO
                    : reply == CV_MAP_PRESENTATION ? CV_MAP_MAIN_PRESENTATION
                                                   : CV_MAP_MAIN_ONLY;
        }
        unsigned char response[CV_MAP_ZOOM_REPLY_BYTES];
        response[0] = (unsigned char)reply;
        uint64_t current = c->video_active ? c->video_epoch : 0;
        for (unsigned i = 0; i < CV_MAP_EPOCH_BYTES; ++i) {
            response[1 + i] = (unsigned char)(current >> ((CV_MAP_EPOCH_BYTES - 1 - i) * 8));
        }
        size_t bytes = zoom_status ? sizeof(response) : 1;
        if (send(c->client, response, bytes, 0) != (ssize_t)bytes) {
            disconnect_client(c);
            break;
        }
    }
    if (c->client >= 0 && now - c->seen > 3) {
        disconnect_client(c);
    }
    return c->connected;
}
void vs_session_control_close(VSSessionControl *c) {
    disconnect_client(c);
    if (c->listener >= 0) {
        close(c->listener);
    }
    c->listener = -1;
}
