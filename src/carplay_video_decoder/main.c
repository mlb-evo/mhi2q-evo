#include "log.h"
/* P5092 live/replay decoder. Optional route-scoped mode under video service.
 * OMX calls happen on the main thread; callbacks only enqueue ownership/events.
 * Hard process deadline bounds proprietary-driver calls as well as our waits. */
#include "media.h"
#include "frame_area.h"
#include "display.h"
#include "layout.h"
#include "qcom_decoder.h"
#include "../common/carplay_video/intent.h"
#include "../common/carplay_video/decoder_lifetime.h"
#include <OMX_Component.h>
#include "../common/async_log.h"
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <stddef.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#define VP_DIAGNOSTIC_FRAMES 8u
#define MAX_BUFFERS 32
#define MEMORY_LIMIT (64u * 1024u * 1024u * (CARPLAY_SS_PERCENT > 100 ? 2u : 1u))
#define INIT(x)                                                                                    \
    do {                                                                                           \
        memset(&(x), 0, sizeof(x));                                                                \
        (x).nSize = sizeof(x);                                                                     \
        (x).nVersion.nVersion = VP_OMX_VERSION;                                                    \
    } while (0)
#ifdef __QNX__
typedef char assert_port_abi[sizeof(OMX_PARAM_PORTDEFINITIONTYPE) == 96 ? 1 : -1];
typedef char
    assert_width_abi[offsetof(OMX_PARAM_PORTDEFINITIONTYPE, format.video.nFrameWidth) == 0x30 ? 1
                                                                                              : -1];
typedef char assert_get_abi[offsetof(OMX_COMPONENTTYPE, GetParameter) == 0x18 ? 1 : -1];
typedef char assert_set_abi[offsetof(OMX_COMPONENTTYPE, SetParameter) == 0x1c ? 1 : -1];
#endif
static volatile sig_atomic_t stopped;
static void stop_signal(int sig) {
    stopped = sig;
}
static void deadline_signal(int sig) {
    (void)sig;
    _exit(124);
}
static double now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return -1;
    return t.tv_sec + t.tv_nsec / 1e9;
}
static void pause_ms(unsigned ms) {
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}
typedef struct {
    OMX_BUFFERHEADERTYPE *header;
    int state;
    uint64_t order;
    double ready_at;
} Slot; /* 0 app,1 component,2 output ready */
typedef struct {
    OMX_HANDLETYPE handle;
    OMX_PARAM_PORTDEFINITIONTYPE ports[2];
    Slot slots[2][MAX_BUFFERS];
    unsigned count[2];
    pthread_mutex_t lock;
    int wake[2], wake_enabled, wake_pending;
    VPMetrics *metrics;
    double last_callback, callback_gap_max;
    int callback_seen;
    OMX_ERRORTYPE error;
    const char *phase;
    const char *error_phase;
    unsigned error_waiting, error_command, error_parameter;
    OMX_COMMANDTYPE command;
    OMX_U32 parameter;
    int waiting, complete, changed, eos;
    uint64_t order;
    unsigned diagnostic_returns[2];
} Decoder;
static void decoder_phase(Decoder *d, const char *phase) {
    pthread_mutex_lock(&d->lock);
    d->phase = phase;
    pthread_mutex_unlock(&d->lock);
    vp_log("VP OMX-stage=%s mono=%.3f\n", phase, now());
}
static int wake_open(Decoder *d) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, d->wake))
        return -1;
    for (unsigned i = 0; i < 2; ++i) {
        int flags = fcntl(d->wake[i], F_GETFL, 0);
        if (flags < 0 || fcntl(d->wake[i], F_SETFL, flags | O_NONBLOCK) < 0) {
            close(d->wake[0]);
            close(d->wake[1]);
            return -1;
        }
    }
    d->wake_enabled = 1;
    return 0;
}
static void wake_close(Decoder *d) {
    if (d->wake_enabled) {
        close(d->wake[0]);
        close(d->wake[1]);
        d->wake_enabled = 0;
    }
}
/* Called under lock after publishing callback state. One unread byte is enough;
 * callbacks never block on a slow renderer or fill a notification queue. */
static void wake_notify(Decoder *d) {
    if (!d->wake_enabled || d->wake_pending)
        return;
    char byte = 1;
    ssize_t n;
    do {
        n = write(d->wake[1], &byte, 1);
    } while (n < 0 && errno == EINTR);
    if (n == 1 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)))
        d->wake_pending = 1;
    else
        d->error = OMX_ErrorUndefined;
}
static int wait_activity(Decoder *d, VPStream *stream, int packet, int eos_sent, int control_fd) {
    int ready = 0, input_free = 0;
    pthread_mutex_lock(&d->lock);
    /* Drain before inspecting state under the same lock as notification.
     * A callback after unlock leaves a readable byte even before poll starts. */
    if (d->wake_pending) {
        char bytes[32];
        ssize_t n;
        do {
            n = read(d->wake[0], bytes, sizeof(bytes));
        } while (n < 0 && errno == EINTR);
        if (n <= 0) {
            pthread_mutex_unlock(&d->lock);
            return -1;
        }
        d->wake_pending = 0;
    }
    ready = d->error || d->changed;
    for (unsigned i = 0; i < d->count[1]; ++i)
        ready |= d->slots[1][i].state == 2;
    for (unsigned i = 0; i < d->count[0]; ++i)
        input_free |= d->slots[0][i].state == 0;
    pthread_mutex_unlock(&d->lock);
    int feed = input_free && !eos_sent;
    if (stopped || ready || (feed && (packet || stream->deferred_frame || !stream->live)))
        return 0;
    struct pollfd f[3] = {{d->wake[0], POLLIN, 0}, {-1, 0, 0}, {control_fd, POLLIN, 0}};
    if (feed) {
        f[1].fd = stream->fd;
        f[1].events = stream->ready_sent ? POLLIN : POLLOUT;
    } else if (stream->live && !eos_sent) {
        /* Some kernels report HUP only with a requested event. Probe once,
         * then wait without POLLIN so unread frames cannot create a busy loop. */
        struct pollfd source = {stream->fd, POLLIN, 0};
        int status = poll(&source, 1, 0);
        if (status > 0 && (source.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            vp_log("VP source-disconnected input-free=%d revents=0x%x\n", input_free,
                   (unsigned)source.revents);
            return -1;
        }
        if (status < 0 && errno != EINTR)
            return -1;
        f[1].fd = stream->fd;
    }
    /* Control input wakes this wait immediately; the timeout serves housekeeping.
     * Do not poll readable input while OMX owns every input buffer. */
    double poll_start = now();
    int result = poll(f, 3, 50);
    int poll_error = errno;
    double poll_end = now();
    if (d->metrics) {
        vp_metrics_poll(d->metrics, poll_start, poll_end, 50);
        /* How long a picture was already ready when poll returned. This is
         * not pure scheduler latency: it includes notification/lock delays. */
        pthread_mutex_lock(&d->lock);
        for (unsigned i = 0; i < d->count[1]; ++i)
            if (d->slots[1][i].state == 2 && d->slots[1][i].header->nFilledLen)
                vp_metrics_peak(d->metrics, VP_WAKE_LAG,
                                (poll_end - d->slots[1][i].ready_at) * 1000);
        pthread_mutex_unlock(&d->lock);
    }
    if (result < 0)
        return poll_error == EINTR ? 0 : -1;
    if (f[0].revents & (POLLERR | POLLHUP | POLLNVAL))
        return -1;
    if (!feed && (f[1].revents & (POLLERR | POLLHUP | POLLNVAL))) {
        vp_log("VP source-disconnected input-free=%d revents=0x%x\n", input_free,
               (unsigned)f[1].revents);
        return -1;
    }
    return 0; /* Source EOF/errors are handled by the normal record reader. */
}
static OMX_ERRORTYPE event(OMX_HANDLETYPE h, OMX_PTR app, OMX_EVENTTYPE e, OMX_U32 a, OMX_U32 b,
                           OMX_PTR data) {
    (void)h;
    (void)data;
    Decoder *d = app;
    pthread_mutex_lock(&d->lock);
    if (e == OMX_EventError) {
        d->error = (OMX_ERRORTYPE)a;
        d->error_phase = d->phase;
        d->error_waiting = d->waiting;
        d->error_command = (unsigned)d->command;
        d->error_parameter = (unsigned)d->parameter;
    } else if (e == OMX_EventCmdComplete && d->waiting && a == (OMX_U32)d->command &&
               b == d->parameter)
        d->complete = 1;
    else if (e == OMX_EventPortSettingsChanged && a == 1)
        d->changed = 1;
    else if (e == OMX_EventBufferFlag && a == 1 && (b & OMX_BUFFERFLAG_EOS))
        d->eos = 1;
    const char *phase = d->phase ? d->phase : "unknown";
    unsigned waiting = d->waiting, command_id = (unsigned)d->command;
    unsigned parameter = (unsigned)d->parameter;
    wake_notify(d);
    pthread_mutex_unlock(&d->lock);
    if (e == OMX_EventError)
        vp_log("VP OMX-error stage=%s code=0x%08x waiting=%u command=%u target=%u mono=%.3f\n",
               phase, (unsigned)a, waiting, command_id, parameter, now());
    vp_log("VP event=%u data1=0x%08x data2=0x%08x\n", (unsigned)e, (unsigned)a, (unsigned)b);
    return OMX_ErrorNone;
}
static OMX_ERRORTYPE returned(Decoder *d, OMX_BUFFERHEADERTYPE *buffer, unsigned port) {
    pthread_mutex_lock(&d->lock);
    int found = 0;
    for (unsigned i = 0; i < d->count[port]; ++i)
        if (d->slots[port][i].header == buffer) {
            if (d->slots[port][i].state != 1)
                d->error = OMX_ErrorUndefined;
            d->slots[port][i].order = ++d->order;
            d->slots[port][i].ready_at = now();
            if (port && buffer->nFilledLen) {
                double at = d->slots[port][i].ready_at;
                double gap = (at - d->last_callback) * 1000;
                if (d->callback_seen && gap > d->callback_gap_max)
                    d->callback_gap_max = gap;
                d->last_callback = at;
                d->callback_seen = 1;
            }
            if (d->diagnostic_returns[port]++ < VP_DIAGNOSTIC_FRAMES)
                cp_log_printf(
                    "VP omx_return port=%u index=%u bytes=%u flags=0x%x pts=%lld mono=%.3f\n", port,
                    i, (unsigned)buffer->nFilledLen, (unsigned)buffer->nFlags,
                    (long long)buffer->nTimeStamp, now());
            d->slots[port][i].state = port ? 2 : 0;
            found = 1;
            break;
        }
    if (!found)
        d->error = OMX_ErrorBadParameter;
    wake_notify(d);
    pthread_mutex_unlock(&d->lock);
    return OMX_ErrorNone;
}
static OMX_ERRORTYPE empty_done(OMX_HANDLETYPE h, OMX_PTR p, OMX_BUFFERHEADERTYPE *b) {
    (void)h;
    return returned(p, b, 0);
}
static OMX_ERRORTYPE fill_done(OMX_HANDLETYPE h, OMX_PTR p, OMX_BUFFERHEADERTYPE *b) {
    (void)h;
    return returned(p, b, 1);
}
static int command(Decoder *d, OMX_COMMANDTYPE cmd, OMX_U32 parameter) {
    pthread_mutex_lock(&d->lock);
    d->waiting = 1;
    d->complete = 0;
    d->command = cmd;
    d->parameter = parameter;
    pthread_mutex_unlock(&d->lock);
    OMX_ERRORTYPE e = OMX_SendCommand(d->handle, cmd, parameter, NULL);
    vp_log("VP command=%u target=%u status=0x%08x\n", (unsigned)cmd, (unsigned)parameter,
           (unsigned)e);
    return e ? -1 : 0;
}
static int wait_command(Decoder *d) {
    double end = now() + 4;
    while (now() < end) {
        pthread_mutex_lock(&d->lock);
        int ready = d->complete;
        OMX_ERRORTYPE error = d->error;
        pthread_mutex_unlock(&d->lock);
        if (error)
            return -1;
        if (ready)
            return 0;
        pause_ms(5);
    }
    vp_log("VP command-timeout\n");
    return -1;
}
static int definition_at(Decoder *d, unsigned port, const char *stage) {
    OMX_PARAM_PORTDEFINITIONTYPE *p = &d->ports[port];
    INIT(*p);
    p->nPortIndex = port;
    OMX_ERRORTYPE e = OMX_GetParameter(d->handle, OMX_IndexParamPortDefinition, p);
    if (e) {
        vp_log("VP get-port=%u status=0x%08x\n", port, (unsigned)e);
        return -1;
    }
    vp_log("VP port=%u count=%u min=%u bytes=%u size=%ux%u stride=%d slice=%u color=0x%08x "
           "compression=%u stage=%s enabled=%u populated=%u alignment=%u contiguous=%u "
           "framerate-q16=%u\n",
           port, (unsigned)p->nBufferCountActual, (unsigned)p->nBufferCountMin,
           (unsigned)p->nBufferSize, (unsigned)p->format.video.nFrameWidth,
           (unsigned)p->format.video.nFrameHeight, (int)p->format.video.nStride,
           (unsigned)p->format.video.nSliceHeight, (unsigned)p->format.video.eColorFormat,
           (unsigned)p->format.video.eCompressionFormat, stage, (unsigned)p->bEnabled,
           (unsigned)p->bPopulated, (unsigned)p->nBufferAlignment, (unsigned)p->bBuffersContiguous,
           (unsigned)p->format.video.xFramerate);
    if (p->eDomain != OMX_PortDomainVideo || p->eDir != (port ? OMX_DirOutput : OMX_DirInput) ||
        !p->nBufferCountActual || p->nBufferCountActual > MAX_BUFFERS ||
        p->nBufferCountActual < p->nBufferCountMin || !p->nBufferSize ||
        p->nBufferSize > VP_LIMIT ||
        (uint64_t)p->nBufferCountActual * p->nBufferSize > MEMORY_LIMIT / 2)
        return -1;
    return 0;
}
static int definition(Decoder *d, unsigned port) {
    return definition_at(d, port, d->phase ? d->phase : "unknown");
}
static int output_layout(Decoder *d) {
    OMX_VIDEO_PORTDEFINITIONTYPE *v = &d->ports[1].format.video;
    if (!vp_layout_valid(v->nFrameWidth, v->nFrameHeight, v->nStride, v->nSliceHeight,
                         d->ports[1].nBufferSize) ||
        (unsigned)v->eColorFormat != VP_QCOM_TILE) {
        vp_log("VP unsupported-output: requires configured dimensions and bounded QCOM tiled NV12 "
               "layout\n");
        return -1;
    }
    return 0;
}
static int configure_decoder_order(Decoder *d) {
    OMX_INDEXTYPE index;
    VPQcomDisplayPictureBuffer mode;
    INIT(mode);
    const char *stage = "extension";
    OMX_ERRORTYPE e = OMX_GetExtensionIndex(d->handle, VP_QCOM_DPB_EXTENSION, &index);
    if (!e) {
        stage = "get";
        e = OMX_GetParameter(d->handle, index, &mode);
    }
    if (!e) {
        mode.bEnable = OMX_TRUE;
        mode.eOutputPictureOrder = VP_QCOM_PICTURE_ORDER_DECODE;
        stage = "set";
        e = OMX_SetParameter(d->handle, index, &mode);
    }
    if (e) {
        vp_log("VP decoder-order stage=%s status=0x%08x\n", stage, (unsigned)e);
        return -1;
    }
    vp_log("VP decoder-order enabled=1 order=decode\n");
    return 0;
}
static int configure(Decoder *d) {
    /* Match stock before port configuration; sparse UI updates must not wait
     * for subsequent pictures just to leave the display-order queue. */
    if (configure_decoder_order(d) || definition(d, 0) || definition(d, 1))
        return -1;
    d->ports[0].format.video.nFrameWidth = CP_VIDEO_W;
    d->ports[0].format.video.nFrameHeight = CP_CODED_H;
    d->ports[0].format.video.xFramerate = 30u << 16;
    d->ports[0].format.video.eCompressionFormat = OMX_VIDEO_CodingAVC;
    OMX_ERRORTYPE e = OMX_SetParameter(d->handle, OMX_IndexParamPortDefinition, &d->ports[0]);
    if (e) {
        vp_log("VP set-input status=0x%08x requested=%dx%d " CP_SS_MARKER "\n", (unsigned)e,
               CP_VIDEO_W, CP_CODED_H);
        return -1;
    }
    for (unsigned i = 0; i < 64; ++i) {
        OMX_VIDEO_PARAM_PORTFORMATTYPE f;
        INIT(f);
        f.nPortIndex = 1;
        f.nIndex = i;
        e = OMX_GetParameter(d->handle, OMX_IndexParamVideoPortFormat, &f);
        if (e)
            break;
        vp_log("VP output-format index=%u color=0x%08x\n", i, (unsigned)f.eColorFormat);
    }
    /* The P5092 driver advertises tiled NV12 only and ignores linear requests.
     * Accept its verified enum directly, retaining strict geometry checks. */
    if (definition(d, 1))
        return -1;
    if ((unsigned)d->ports[1].format.video.eColorFormat == VP_QCOM_TILE) {
        if (output_layout(d))
            return -1;
        vp_log("VP output-format=qcom-64x32-tiled cpu-unpack=0\n");
        return definition(d, 0);
    }
    vp_log("VP unsupported output format: EGLImage requires QCOM tiled NV12\n");
    return -1;
}

static int allocate(Decoder *d, unsigned port) {
    OMX_PARAM_PORTDEFINITIONTYPE *p = &d->ports[port];
    for (unsigned i = 0; i < p->nBufferCountActual; ++i) {
        Slot *s = &d->slots[port][i];
        OMX_ERRORTYPE e = OMX_AllocateBuffer(d->handle, &s->header, port, s, p->nBufferSize);
        vp_log("VP allocate-buffer port=%u index=%u requested-bytes=%u actual-bytes=%u "
               "status=0x%08x header=%d storage=%d\n",
               port, i, (unsigned)p->nBufferSize, s->header ? (unsigned)s->header->nAllocLen : 0,
               (unsigned)e, s->header != NULL, s->header && s->header->pBuffer);
        if (e || !s->header || !s->header->pBuffer || s->header->nAllocLen < p->nBufferSize) {
            vp_log("VP allocate port=%u index=%u status=0x%08x\n", port, i, (unsigned)e);
            return -1;
        }
        s->state = 0;
        d->count[port] = i + 1;
    }
    return 0;
}
static int owned(Decoder *d, unsigned port) {
    int n = 0;
    pthread_mutex_lock(&d->lock);
    for (unsigned i = 0; i < d->count[port]; ++i)
        n += d->slots[port][i].state == 1;
    pthread_mutex_unlock(&d->lock);
    return n;
}
static int free_port(Decoder *d, unsigned port) {
    if (owned(d, port))
        return -1;
    for (unsigned i = 0; i < d->count[port]; ++i)
        if (d->slots[port][i].header) {
            OMX_ERRORTYPE e = OMX_FreeBuffer(d->handle, port, d->slots[port][i].header);
            if (e)
                return -1;
            d->slots[port][i].header = NULL;
            d->slots[port][i].state = 0;
        }
    d->count[port] = 0;
    return 0;
}
static int fill(Decoder *d, unsigned i) {
    Slot *s = &d->slots[1][i];
    s->header->nFilledLen = 0;
    s->header->nOffset = 0;
    s->header->nFlags = 0;
    pthread_mutex_lock(&d->lock);
    s->state = 1;
    pthread_mutex_unlock(&d->lock);
    double refill_start = now();
    OMX_ERRORTYPE e = OMX_FillThisBuffer(d->handle, s->header);
    if (d->metrics)
        vp_metrics_peak(d->metrics, VP_REFILL, (now() - refill_start) * 1000);
    if (e) {
        pthread_mutex_lock(&d->lock);
        s->state = 0;
        pthread_mutex_unlock(&d->lock);
    }
    int trace_fill = e || (d->phase && !strcmp(d->phase, "prime-output"));
    if (trace_fill)
        vp_log("VP fill-output index=%u status=0x%08x allocated-bytes=%u mono=%.3f\n", i,
               (unsigned)e, (unsigned)s->header->nAllocLen, now());
    return e ? -1 : 0;
}
static int slot_find(Decoder *d, unsigned port, int state) {
    int result = -1;
    pthread_mutex_lock(&d->lock);
    for (unsigned i = 0; i < d->count[port]; ++i)
        if (d->slots[port][i].state == state &&
            (result < 0 || d->slots[port][i].order < d->slots[port][result].order))
            result = (int)i;
    if (port && result >= 0)
        d->slots[port][result].state = 0;
    pthread_mutex_unlock(&d->lock);
    return result;
}
/* Dropping already-decoded pictures preserves H.264 references in OMX. */
static int newer_picture(Decoder *d) {
    int found = 0;
    pthread_mutex_lock(&d->lock);
    for (unsigned i = 0; i < d->count[1]; ++i)
        if (d->slots[1][i].state == 2 && d->slots[1][i].header->nFilledLen) {
            found = 1;
            break;
        }
    pthread_mutex_unlock(&d->lock);
    return found;
}
static int present_shared(Decoder *d, VPDisplay *display, unsigned slot, int *held) {
    if (vp_display_shared_frame(display, slot))
        return -1;
    /* The display completed GPU reads; current remains immutable for refresh. */
    if (*held >= 0 && fill(d, (unsigned)*held))
        return -1;
    *held = (int)slot;
    return 0;
}
static int allocate_shared(Decoder *d, VPDisplay *display) {
    OMX_VIDEO_PORTDEFINITIONTYPE *v = &d->ports[1].format.video;
    if (output_layout(d) || vp_display_shared(display, d->ports[1].nBufferCountActual,
                                              d->ports[1].nBufferSize, v->nStride, v->nSliceHeight))
        return -1;
    for (unsigned i = 0; i < d->ports[1].nBufferCountActual; ++i) {
        Slot *slot = &d->slots[1][i];
        void *pixels = vp_display_buffer(display, i);
        OMX_ERRORTYPE e =
            OMX_UseBuffer(d->handle, &slot->header, 1, slot, d->ports[1].nBufferSize, pixels);
        vp_log("VP use-buffer port=1 index=%u requested-bytes=%u actual-bytes=%u "
               "status=0x%08x header=%d storage-match=%d\n",
               i, (unsigned)d->ports[1].nBufferSize,
               slot->header ? (unsigned)slot->header->nAllocLen : 0, (unsigned)e,
               slot->header != NULL, slot->header && slot->header->pBuffer == pixels);
        if (e || !slot->header)
            return -1;
        d->count[1] = i + 1;
        if (slot->header->pBuffer != pixels || slot->header->nAllocLen < d->ports[1].nBufferSize)
            return -1;
    }
    return 0;
}
int main(int argc, char **argv) {
    if (vp_log_start(STDERR_FILENO))
        return 1;
    atexit(vp_log_stop);
    if (argc < 2 || argc > 8) {
        vp_log("usage: carplay_video_decoder --live|CAPTURE.apv [--display] [--seconds=0|10..300] "
               "[--no-overlay] [--stream-fd=N] | --live --display --no-overlay "
               "--auto-session=TOKEN\n");
        return 2;
    }
    const char *auto_session = NULL;
    int control_fd = -1, stream_fd = -1;
    int show = 0, duration = CP_DECODER_DEFAULT_PROBE_SECONDS, overlay = 1,
        live = !strcmp(argv[1], "--live");
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "--display"))
            show = 1;
        else if (!strncmp(argv[i], "--auto-session=", 15)) {
            auto_session = argv[i] + 15;
            if (!vp_token_valid(auto_session))
                return 2;
        } else if (!strncmp(argv[i], "--ipc-fd=", 9)) {
            char *end;
            long fd = strtol(argv[i] + 9, &end, 10);
            if (*end || fd < 3 || fd > 1024)
                return 2;
            control_fd = (int)fd;
        } else if (!strncmp(argv[i], "--stream-fd=", 12)) {
            char *end;
            errno = 0;
            long fd = strtol(argv[i] + 12, &end, 10);
            if (errno || end == argv[i] + 12 || *end || fd < 3 || fd > 1024 || stream_fd >= 0)
                return 2;
            stream_fd = (int)fd;
        } else if (!strcmp(argv[i], "--no-overlay"))
            overlay = 0;
        else if (!strncmp(argv[i], "--seconds=", 10)) {
            char *end;
            errno = 0;
            long n = strtol(argv[i] + 10, &end, 10);
            if (errno || end == argv[i] + 10 || *end || n < 0 ||
                (n != CP_DECODER_SERVICE_SECONDS && n < (long)CP_DECODER_MIN_PROBE_SECONDS) ||
                n > (long)CP_DECODER_MAX_PROBE_SECONDS)
                return 2;
            duration = (int)n;
        } else
            return 2;
    }
    if (duration == CP_DECODER_SERVICE_SECONDS && (!live || stream_fd < 0 || auto_session))
        return 2;
    const int session_lifetime = auto_session || duration == CP_DECODER_SERVICE_SECONDS;
    /* Main presentation uses the inherited stream only. Cluster display uses
     * its separate control/session contract; diagnostic builds prohibit graphics. */
    if (stream_fd >= 0 && (!live || stream_fd == control_fd))
        return 2;
#ifndef CARPLAY_MAIN_DISPLAY
    if (stream_fd >= 0 && (show || control_fd >= 0) && !auto_session)
        return 2;
#endif
#ifdef CARPLAY_MAIN_DISPLAY
    if (stream_fd < 0 || !live || !show || auto_session || control_fd >= 0)
        return 2;
    overlay = 0;
    vp_log("VP " CP_MAIN_MARKER "\n");
#endif
#ifdef CARPLAY_CLUSTER_DIAGNOSTIC
    if (stream_fd < 0 || !live || show || auto_session || control_fd >= 0)
        return 2;
    vp_log("VP " CP_CLUSTER_MARKER "\n");
#endif
    if (auto_session && (!live || !show || control_fd < 0 || stream_fd < 0))
        return 2;
    if (control_fd >= 0) {
        int flags = fcntl(control_fd, F_GETFL, 0);
        if (flags < 0 || fcntl(control_fd, F_SETFL, flags | O_NONBLOCK))
            return 2;
    }
    setvbuf(stderr, NULL, _IONBF, 0);
#ifdef CARPLAY_MAIN_DISPLAY
    const char *display_name = "MMI-1024x480-id59";
#else
    const char *display_name = "VC-1440x455";
#endif
    vp_log("VP " CP_SS_MARKER " source=%dx%d display=%s\n", CP_VIDEO_W, CP_CODED_H,
           show ? display_name : "disabled");
    vp_log("VP decoder-revision=30 safe-frame=0 eglimage-only=1 metrics=1 graphics-before-omx=1\n");
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);
    signal(SIGALRM, deadline_signal);
    alarm(session_lifetime ? CP_DECODER_STARTUP_WATCHDOG_SECONDS
                           : (unsigned)duration + CP_DECODER_STARTUP_WATCHDOG_SECONDS);
    vp_log("VP decoder-lifetime mode=%s seconds=%d\n",
           session_lifetime ? "session" : "bounded_probe", duration);
    Decoder d;
    memset(&d, 0, sizeof(d));
    pthread_mutex_init(&d.lock, NULL);
    VPStream stream;
    int opened = -1;
    double connect_until = now() + 10;
    do {
        opened = stream_fd >= 0 ? vp_stream_from_fd(&stream, stream_fd)
                 : live         ? vp_stream_live(&stream, "/tmp/carplay_alt_video.endpoint")
                                : vp_stream_open(&stream, argv[1]);
        if (!opened || !live || stream_fd >= 0 || stopped)
            break;
        pause_ms(100);
    } while (now() < connect_until);
    if (!opened && auto_session)
        stream.view_supported = 1;
    if (opened) {
        vp_log("VP source-unavailable (see source-connect-failed and APALT "
               "live-start/live-open-failed)\n");
        return 1;
    }
    if (wake_open(&d)) {
        vp_stream_close(&stream);
        return 1;
    }
    VPMetrics metrics;
    vp_metrics_init(&metrics, now(), clock());
    d.metrics = &metrics;
    VPDisplay *display = NULL;
    if (show) {
        vp_log("VP graphics-init before OMX load; video hidden until first frame\n");
        display = vp_display_open(&metrics, overlay);
        if (display)
            vp_display_control_fd(display, control_fd);
        if (!display)
            goto startup_fail;
    }
    void *lib = dlopen("libOmxCore.so", RTLD_NOW | RTLD_LOCAL);
    OMX_ERRORTYPE(*init)
    (void) = NULL, (*deinit)(void) = NULL,
    (*get)(OMX_HANDLETYPE *, OMX_STRING, OMX_PTR, OMX_CALLBACKTYPE *) = NULL,
    (*release)(OMX_HANDLETYPE) = NULL;
    if (!lib) {
        vp_log("VP dlopen: %s\n", dlerror());
        goto startup_fail;
    }
#define LOAD(field, name)                                                                          \
    do {                                                                                           \
        void *p = dlsym(lib, name);                                                                \
        memcpy(&field, &p, sizeof(p));                                                             \
        if (!field) {                                                                              \
            vp_log("VP missing %s\n", name);                                                       \
            goto startup_fail;                                                                     \
        }                                                                                          \
    } while (0)
    LOAD(init, "OMX_Init");
    LOAD(deinit, "OMX_Deinit");
    LOAD(get, "OMX_GetHandle");
    LOAD(release, "OMX_FreeHandle");
    OMX_ERRORTYPE e = init();
    vp_log("VP OMX_Init=0x%08x\n", (unsigned)e);
    if (e)
        goto startup_fail;
    OMX_CALLBACKTYPE callbacks = {event, empty_done, fill_done};
    e = get(&d.handle, "OMX.qcom.video.decoder.avc", &d, &callbacks);
    vp_log("VP second-decoder GetHandle=0x%08x\n", (unsigned)e);
    if (e || !d.handle) {
        deinit();
        goto startup_fail;
    }
    int result = 1, executing = 0, clean = 0, eos_sent = 0, packet_type = -1, held = -1;
    int shared = show;
    vp_log("VP renderer=%s\n", shared ? "eglimage" : "decode-only");
    VPFrameAreas areas = {0};
    unsigned decoded = 0, submitted = 0, dropped_output = 0;
    uint8_t *packet = NULL;
    size_t packet_size = 0, packet_offset = 0;
    double start = now(), last_output = start, last_input = start, last_refresh = start,
           last_intent = 0;
    decoder_phase(&d, "configure");
    if (configure(&d))
        goto done;
    if (definition_at(&d, 0, "configured") || definition_at(&d, 1, "configured"))
        goto done;
    decoder_phase(&d, "idle-command");
    if (command(&d, OMX_CommandStateSet, OMX_StateIdle))
        goto done;
    decoder_phase(&d, "allocate-input");
    if (allocate(&d, 0))
        goto done;
    decoder_phase(&d, shared ? "use-screen-output" : "allocate-output");
    if (shared ? allocate_shared(&d, display) : allocate(&d, 1))
        goto done;
    decoder_phase(&d, "idle-wait");
    if (wait_command(&d))
        goto done;
    if (definition_at(&d, 0, "allocated-idle") || definition_at(&d, 1, "allocated-idle"))
        goto done;
    decoder_phase(&d, "executing-command");
    if (command(&d, OMX_CommandStateSet, OMX_StateExecuting) || wait_command(&d))
        goto done;
    executing = 1;
    if (definition_at(&d, 0, "before-prime-output") || definition_at(&d, 1, "before-prime-output"))
        goto done;
    decoder_phase(&d, "prime-output");
    for (unsigned i = 0; i < d.count[1]; ++i)
        if (fill(&d, i))
            goto done;
    decoder_phase(&d, "receive-input");
    start = last_output = last_refresh = now();
    double previous_pass = 0, last_stall_log = 0;
    while (!stopped && (session_lifetime || now() - start < duration)) {
        double work_start = now();
        if (previous_pass)
            vp_metrics_peak(&metrics, VP_CYCLE, (work_start - previous_pass) * 1000);
        previous_pass = work_start;
        if (session_lifetime && now() - last_intent >= 0.25) {
            last_intent = now();
            alarm(CP_DECODER_STALL_WATCHDOG_SECONDS); /* Sliding stall watchdog. */
        }
        /* Control must run before OMX/GPU work, on every pass. The idle poll
         * also watches this socket, independently of video buffer availability. */
        if (auto_session && vp_display_control(display)) {
            result = 0;
            break;
        }
        if (display && vp_stream_view(&stream, vp_display_view_mode(display)))
            goto done;
        pthread_mutex_lock(&d.lock);
        int changed = d.changed, eos = d.eos;
        OMX_ERRORTYPE error = d.error;
        const char *error_phase = d.error_phase ? d.error_phase : "unknown";
        unsigned error_waiting = d.error_waiting, error_command = d.error_command;
        unsigned error_parameter = d.error_parameter;
        pthread_mutex_unlock(&d.lock);
        if (error) {
            vp_log("VP async-error=0x%08x stage=%s waiting=%u command=%u target=%u\n",
                   (unsigned)error, error_phase, error_waiting, error_command, error_parameter);
            goto done;
        }
        if (changed) {
            vp_log("VP port-change: restart required\n");
            goto done;
        }
        int i = -1;
        /* Drain one bounded batch before feeding more input or sleeping. A
         * backlog must not cost one full main-loop iteration per stale frame.
         * The bound keeps continuous callbacks from starving input/control. */
        for (unsigned output = 0; output < d.count[1]; ++output) {
            i = slot_find(&d, 1, 2);
            if (i < 0)
                break;
            double ready_age = (now() - d.slots[1][i].ready_at) * 1000;
            vp_metrics_peak(&metrics, VP_READY_WAIT, ready_age);
            OMX_BUFFERHEADERTYPE *b = d.slots[1][i].header;
            if (shared && b->pBuffer != vp_display_buffer(display, (unsigned)i))
                goto done;
            if (b->nOffset > b->nAllocLen || b->nFilledLen > b->nAllocLen - b->nOffset)
                goto done;
            if (b->nFlags & OMX_BUFFERFLAG_DATACORRUPT) {
                vp_log("VP corrupt-output\n");
                goto done;
            }
            if (show && b->nFilledLen && !(b->nFlags & OMX_BUFFERFLAG_EOS) && newer_picture(&d)) {
                vp_metrics_output(&metrics, (int64_t)b->nTimeStamp, d.slots[1][i].ready_at);
                vp_metrics_peak(&metrics, VP_DROP_AGE, ready_age);
                (void)vp_area_output(&areas, (int64_t)b->nTimeStamp);
                ++decoded;
                ++dropped_output;
                ++metrics.dropped;
                last_output = now();
                if (fill(&d, (unsigned)i))
                    goto done;
                continue;
            }
            OMX_U32 output_flags = b->nFlags;
            OMX_TICKS output_pts = b->nTimeStamp;
            int recycled = 0;
            if (b->nFilledLen) {
                if (!decoded)
                    vp_log("VP first-output filled=%u alloc=%u offset=%u flags=0x%08x\n",
                           (unsigned)b->nFilledLen, (unsigned)b->nAllocLen, (unsigned)b->nOffset,
                           (unsigned)b->nFlags);
                vp_metrics_peak(&metrics, VP_SHOW_AGE, ready_age);
                double draw_start = now();
                vp_metrics_output(&metrics, (int64_t)b->nTimeStamp, d.slots[1][i].ready_at);
                if (shared) {
                    if (b->nOffset ||
                        b->nFilledLen < vp_layout_bytes(d.ports[1].format.video.nStride,
                                                        d.ports[1].format.video.nSliceHeight))
                        goto done;
                    vp_display_area(display, vp_area_output(&areas, (int64_t)output_pts));
                    if (present_shared(&d, display, (unsigned)i, &held))
                        goto done;
                    recycled = 1; /* Suppress refill of the held current slot. */
                }
                ++decoded;
                last_output = now();
                if (show) {
                    last_refresh = now();
                    double gap = metrics.presented ? (last_refresh - metrics.last_frame) * 1000 : 0;
                    vp_metrics_present(&metrics, last_refresh, (last_refresh - draw_start) * 1000);
                    if (gap > 66.7 && last_refresh - last_stall_log >= 1) {
                        double log_start = now();
                        last_stall_log = last_refresh;
                        vp_log("VP stall at=%.3f pts=%lld gap-ms=%.2f decode-ms=%.2f ready-ms=%.2f "
                               "draw-ms=%.2f render-ms=%.2f swap-ms=%.2f source-age-ms=%.2f "
                               "submitted=%u decoded=%u dropped=%u\n",
                               last_refresh, (long long)output_pts, gap, metrics.decode_ms,
                               ready_age, metrics.draw_ms, metrics.render_ms, metrics.swap_ms,
                               metrics.source_seen ? (last_refresh - metrics.last_source) * 1000
                                                   : -1,
                               submitted, decoded, dropped_output);
                        vp_metrics_peak(&metrics, VP_LOG, (now() - log_start) * 1000);
                    }
                }
                if (decoded == 1)
                    vp_log("VP decoded=%u submitted=%u display-submitted=%d\n", decoded, submitted,
                           show);
            }
            if (output_flags & OMX_BUFFERFLAG_EOS) {
                pthread_mutex_lock(&d.lock);
                d.eos = 1;
                pthread_mutex_unlock(&d.lock);
                eos = 1;
            }
            if (!eos && !recycled && fill(&d, (unsigned)i))
                goto done;
            /* One presented picture per pass; only stale outputs are drained. */
            break;
        }
        if (eos && i < 0) {
            if (live && stream_fd < 0) {
                vp_log("VP source-ended-early elapsed=%.2f target=%d decoded=%u\n", now() - start,
                       duration, decoded);
                goto done;
            }
            if (decoded)
                result = 0;
            if (!show || duration == CP_DECODER_SERVICE_SECONDS)
                break;
        }
        for (unsigned feed = 0; feed < d.count[0] && !eos_sent; ++feed) {
            i = slot_find(&d, 0, 0);
            if (i < 0)
                break;
            if (!packet) {
                double read_start = now();
                packet_type = vp_stream_next(&stream, &packet, &packet_size);
                packet_offset = 0;
                double read_end = now();
                vp_metrics_peak(&metrics, VP_READ, (read_end - read_start) * 1000);
                if (packet_type == 0)
                    vp_metrics_source(&metrics, read_end);
                if (packet_type == 0 && !submitted)
                    vp_log("VP first-input elapsed=%.3f\n", now() - start);
                if (packet_type == 3)
                    goto refresh;
                if (packet_type < 0) {
                    vp_log("VP invalid-record\n");
                    goto done;
                }
            }
            OMX_BUFFERHEADERTYPE *b = d.slots[0][i].header;
            size_t n = packet_size - packet_offset;
            if (n > b->nAllocLen)
                n = b->nAllocLen;
            if (n)
                memcpy(b->pBuffer, packet + packet_offset, n);
            b->nOffset = 0;
            b->nFilledLen = (OMX_U32)n;
            b->nTimeStamp = (OMX_TICKS)((uint64_t)submitted * 1000000 / 30);
            b->nFlags = packet_type == 1 ? OMX_BUFFERFLAG_CODECCONFIG : 0;
            if (packet_type == 2) {
                b->nFlags = OMX_BUFFERFLAG_EOS | OMX_BUFFERFLAG_ENDOFFRAME;
                eos_sent = 1;
            } else if (packet_offset + n == packet_size)
                b->nFlags |= OMX_BUFFERFLAG_ENDOFFRAME;
            pthread_mutex_lock(&d.lock);
            d.slots[0][i].state = 1;
            pthread_mutex_unlock(&d.lock);
            if (packet_type == 0 && packet_offset == 0) {
                /* Start the output deadline anew when an idle stream resumes. */
                double input_at = now();
                if (session_lifetime && decoded &&
                    input_at - last_input > CP_DECODER_OUTPUT_TIMEOUT_SECONDS)
                    last_output = input_at;
                last_input = input_at;
                vp_area_submit(&areas, (int64_t)b->nTimeStamp, stream.area_width);
                vp_metrics_submit(&metrics, (int64_t)b->nTimeStamp, now());
            }
            if (submitted < VP_DIAGNOSTIC_FRAMES && packet_offset == 0)
                cp_log_printf("VP omx_input frame=%u type=%d bytes=%lu chunk=%lu flags=0x%x "
                              "pts=%lld mono=%.3f\n",
                              submitted, packet_type, (unsigned long)packet_size, (unsigned long)n,
                              (unsigned)b->nFlags, (long long)b->nTimeStamp, now());
            double submit_start = now();
            e = OMX_EmptyThisBuffer(d.handle, b);
            vp_metrics_peak(&metrics, VP_SUBMIT, (now() - submit_start) * 1000);
            if (e) {
                vp_log("VP empty status=0x%08x\n", (unsigned)e);
                goto done;
            }
            packet_offset += n;
            if (packet_offset == packet_size) {
                packet = NULL;
                if (packet_type == 0)
                    ++submitted;
            }
        }
    refresh:
        metrics.omx_bytes = 0;
        for (unsigned port = 0; port < 2; ++port)
            for (unsigned j = 0; j < d.count[port]; ++j)
                if (d.slots[port][j].header)
                    metrics.omx_bytes += d.slots[port][j].header->nAllocLen;
        pthread_mutex_lock(&d.lock);
        double callback_gap = d.callback_gap_max;
        d.callback_gap_max = 0;
        pthread_mutex_unlock(&d.lock);
        vp_metrics_peak(&metrics, VP_CALLBACK_GAP, callback_gap);
        if (display && metrics.presented && now() - last_refresh >= 0.1) {
            if (vp_display_refresh(display))
                goto done;
            last_refresh = now();
        }
        if (!eos && cp_decoder_output_stalled(now(), last_output, last_input, session_lifetime,
                                              decoded, owned(&d, 0), packet && packet_type == 0)) {
            vp_log("VP %s configs-seen=%d submitted=%u decoded=%u input-owned=%d output-owned=%d "
                   "packet-pending=%d output-gap-ms=%.0f\n",
                   submitted ? "decoder-output-timeout" : "source-frame-timeout",
                   stream.nal_size != 0, submitted, decoded, owned(&d, 0), owned(&d, 1),
                   packet != NULL, (now() - last_output) * 1000);
            goto done;
        }
        vp_metrics_peak(&metrics, VP_WORK, (now() - work_start) * 1000);
        vp_metrics_sample(&metrics, now());
        if (wait_activity(&d, &stream, packet != NULL, eos_sent, auto_session ? control_fd : -1))
            goto done;
    }
    if (!session_lifetime && live && decoded && !stopped && now() - start >= duration)
        result = 0;
done:
    if (session_lifetime || display)
        alarm(CP_DECODER_CLEANUP_WATCHDOG_SECONDS); /* Bound teardown even after a route ends. */
    /* Java retains the connection-owned composition; background survives this process. */
    if (vp_display_retire(display))
        result = 1;
    vp_stream_close(&stream);
    if (executing && !command(&d, OMX_CommandStateSet, OMX_StateIdle) && !wait_command(&d))
        executing = 0;
    if (!executing && !owned(&d, 0) && !owned(&d, 1)) {
        OMX_STATETYPE state;
        e = OMX_GetState(d.handle, &state);
        if (!e && state == OMX_StateIdle) {
            if (!command(&d, OMX_CommandStateSet, OMX_StateLoaded) && !free_port(&d, 0) &&
                !free_port(&d, 1) && !wait_command(&d))
                clean = 1;
        } else if (!e && state == OMX_StateLoaded && !d.count[0] && !d.count[1])
            clean = 1;
    }
    int omx_released = 0;
    if (clean) {
        e = release(d.handle);
        vp_log("VP OMX_FreeHandle=0x%08x\n", (unsigned)e);
        if (e)
            clean = 0;
        else {
            omx_released = 1;
            /* Test balanced OMX shutdown while EGL and its imports still live.
             * No retries or additional OMX_Init calls to conceal a vendor error. */
            double deinit_start = now();
            e = deinit();
            vp_log("VP OMX_Deinit=0x%08x elapsed-ms=%.2f order=before-graphics-close\n",
                   (unsigned)e, (now() - deinit_start) * 1000);
            if (e)
                clean = 0;
        }
    }
    if (omx_released) {
        if (vp_display_close(display)) {
            result = 1;
            clean = 0;
        }
    } else
        vp_log("VP graphics retained: OMX still owns resources; process exit follows\n");
    vp_log("VP STOP result=%d decoded=%u submitted=%u cleanup=%d signal=%d elapsed=%.2f target=%d "
           "dropped-output=%u\n",
           result, decoded, submitted, clean, (int)stopped, now() - start, duration,
           dropped_output);
    /* Do not unload callback code or free in-flight buffers on a failed OMX
     * transition. Process exit releases this probe; no other process is killed. */
    vp_log_stop(); /* _exit bypasses atexit; bounded drain preserves the final report. */
    _exit(result || !clean ? 1 : 0);
startup_fail:
    vp_display_close(display);
    vp_stream_close(&stream);
    wake_close(&d);
    return 1;
}
