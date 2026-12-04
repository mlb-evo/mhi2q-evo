/* Exercise actual callback/queue code without pretending to decode H.264. */
#include <poll.h>
static int test_poll(struct pollfd *, nfds_t, int);
#define poll test_poll
#define dlopen test_dlopen
#define dlerror test_dlerror
#define main probe_main_unused
#include "../src/carplay_video_decoder/main.c"
#undef main
#undef poll
#undef dlopen
#undef dlerror
#include <assert.h>
static Decoder *inject_decoder;
static OMX_BUFFERHEADERTYPE *inject_buffer;
static unsigned poll_calls;
static int polled_source, expect_control = -1;
static short polled_source_events;
static int test_poll(struct pollfd *fds, nfds_t n, int timeout) {
    if (n == 1) {
        assert(timeout == 0 && fds[0].events == POLLIN);
        return poll(fds, n, timeout);
    }
    ++poll_calls;
    polled_source = fds[1].fd;
    polled_source_events = fds[1].events;
    assert(n == 3 && timeout == 50);
    if (expect_control >= 0) {
        assert(fds[2].fd == expect_control && fds[2].events == POLLIN);
        int result = poll(fds, n, 0);
        assert(result > 0 && (fds[2].revents & (POLLIN | POLLHUP)));
        expect_control = -1;
        return result;
    }
    if (inject_decoder) {
        /* Deterministically land in the state-check -> poll race window. */
        returned(inject_decoder, inject_buffer, 1);
        inject_decoder = NULL;
        int result = poll(fds, n, 0);
        assert(result > 0 && (fds[0].revents & POLLIN));
        return result;
    }
    return poll(fds, n, timeout);
}
static void wake_test(void) {
    Decoder d;
    memset(&d, 0, sizeof(d));
    pthread_mutex_init(&d.lock, NULL);
    assert(!wake_open(&d));
    OMX_BUFFERHEADERTYPE input, output;
    INIT(input);
    INIT(output);
    d.count[0] = d.count[1] = 1;
    d.slots[0][0].header = &input;
    d.slots[0][0].state = 1;
    d.slots[1][0].header = &output;
    d.slots[1][0].state = 1;
    int source[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, source));
    VPStream stream;
    memset(&stream, 0, sizeof(stream));
    stream.live = stream.ready_sent = 1;
    stream.fd = source[0];
    inject_decoder = &d;
    inject_buffer = &output;
    assert(!wait_activity(&d, &stream, 0, 0, -1)); /* callback immediately before poll */
    assert(d.wake_pending && d.slots[1][0].state == 2);
    unsigned calls = poll_calls;
    assert(!wait_activity(&d, &stream, 0, 0, -1) && poll_calls == calls); /* queued output */
    assert(!d.wake_pending && slot_find(&d, 1, 2) == 0);
    /* A readable source must not spin when no input buffer is available. */
    assert(write(source[1], "x", 1) == 1);
    assert(!wait_activity(&d, &stream, 0, 0, -1) && polled_source == source[0] &&
           polled_source_events == 0);
    /* View wakes the idle decoder even while OMX owns all input buffers. */
    int control[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, control));
    assert(write(control[1], "S", 1) == 1);
    expect_control = control[0];
    assert(!wait_activity(&d, &stream, 0, 0, control[0]) && expect_control == -1);
    char command;
    assert(read(control[0], &command, 1) == 1 && command == 'S');
    close(control[1]);
    expect_control = control[0];
    assert(!wait_activity(&d, &stream, 0, 0, control[0]) && expect_control == -1);
    close(control[0]);
    returned(&d, &input, 0);
    assert(!wait_activity(&d, &stream, 0, 0, -1) && polled_source == source[0]);
    char byte;
    assert(read(source[0], &byte, 1) == 1);
    calls = poll_calls;
    assert(!wait_activity(&d, &stream, 1, 0, -1) && poll_calls == calls); /* retained packet */
    stream.deferred_frame = (uint8_t *)&byte;
    assert(!wait_activity(&d, &stream, 0, 0, -1) && poll_calls == calls);
    stream.deferred_frame = NULL;
    stream.ready_sent = 0;
    assert(!wait_activity(&d, &stream, 0, 0, -1) && polled_source == source[0]); /* R writable */
    stream.ready_sent = 1;
    pthread_mutex_lock(&d.lock);
    for (unsigned i = 0; i < 10000; ++i)
        wake_notify(&d);
    pthread_mutex_unlock(&d.lock);
    struct pollfd f = {d.wake[0], POLLIN, 0};
    assert(poll(&f, 1, 0) == 1);
    assert(!wait_activity(&d, &stream, 0, 1, -1) && polled_source == -1); /* EOS: timer only */
    assert(poll(&f, 1, 0) == 0); /* notifications coalesce into exactly one byte */
    d.slots[0][0].state = 1;
    close(source[1]);
    source[1] = -1;
    assert(wait_activity(&d, &stream, 0, 0, -1) == -1);
    assert(polled_source_events == 0); /* Closed producer wakes a blocked decoder. */
    event(NULL, &d, OMX_EventError, OMX_ErrorUndefined, 0, NULL);
    calls = poll_calls;
    assert(!wait_activity(&d, &stream, 0, 0, -1) && poll_calls == calls);
    close(source[0]);
    wake_close(&d);
    pthread_mutex_destroy(&d.lock);
}
static int open_calls, close_calls, load_calls, display_fails, expect_show;
VPDisplay *vp_display_open(VPMetrics *m, int overlay) {
    (void)m;
    (void)overlay;
    ++open_calls;
    return display_fails ? NULL : (VPDisplay *)1;
}
void *test_dlopen(const char *name, int flags) {
    (void)flags;
    assert(!strcmp(name, "libOmxCore.so"));
    assert(open_calls == expect_show);
    ++load_calls;
    return NULL;
}
char *test_dlerror(void) {
    return "forced-load-failure";
}
void vp_display_control_fd(VPDisplay *v, int fd) {
    (void)v;
    (void)fd;
}
int vp_display_control(VPDisplay *v) {
    (void)v;
    return 0;
}
int vp_display_shared(VPDisplay *v, unsigned count, unsigned bytes, int stride, unsigned slice) {
    (void)v;
    (void)count;
    (void)bytes;
    (void)stride;
    (void)slice;
    return -1;
}
void *vp_display_buffer(VPDisplay *v, unsigned slot) {
    (void)v;
    (void)slot;
    return NULL;
}
static int shared_present_fail;
static Decoder *shared_decoder;
static unsigned shared_present_calls;
void vp_display_area(VPDisplay *v, unsigned width) {
    (void)v;
    (void)width;
}
int vp_display_shared_frame(VPDisplay *v, unsigned slot) {
    (void)v;
    assert(shared_decoder && shared_decoder->slots[1][slot].state == 0);
    ++shared_present_calls;
    return shared_present_fail ? -1 : 0;
}
int vp_display_retire(VPDisplay *v) {
    (void)v;
    return 0;
}

int vp_display_view_mode(VPDisplay *v) {
    (void)v;
    return -1;
}
int vp_display_refresh(VPDisplay *v) {
    (void)v;
    return -1;
}
int vp_display_close(VPDisplay *v) {
    if (v) {
        assert(v == (VPDisplay *)1);
        ++close_calls;
    }
    return 0;
}
static OMX_ERRORTYPE shared_refill(OMX_HANDLETYPE handle, OMX_BUFFERHEADERTYPE *b) {
    (void)handle;
    assert(shared_present_calls == 2); /* Initial presentation and replacement complete first. */
    assert(b == shared_decoder->slots[1][0].header);
    return OMX_ErrorNone;
}
static void shared_hold_test(void) {
    Decoder d;
    memset(&d, 0, sizeof(d));
    pthread_mutex_init(&d.lock, NULL);
    OMX_COMPONENTTYPE c;
    INIT(c);
    c.FillThisBuffer = shared_refill;
    d.handle = &c;
    OMX_BUFFERHEADERTYPE a, b;
    INIT(a);
    INIT(b);
    d.count[1] = 2;
    d.slots[1][0].header = &a;
    d.slots[1][1].header = &b;
    shared_decoder = &d;
    shared_present_calls = 0;
    shared_present_fail = 0;
    int held = -1;
    assert(!present_shared(&d, NULL, 0, &held) && held == 0 && d.slots[1][0].state == 0);
    assert(!present_shared(&d, NULL, 1, &held) && held == 1 && d.slots[1][0].state == 1 &&
           d.slots[1][1].state == 0);
    d.slots[1][0].state = 0;
    shared_present_fail = 1;
    assert(present_shared(&d, NULL, 0, &held) < 0 && held == 1 && d.slots[1][1].state == 0);
    shared_decoder = NULL;
    pthread_mutex_destroy(&d.lock);
    puts("Shared display: hold for idle refresh, recycle old only after new GPU completion, retain "
         "on render failure passed");
}
static unsigned order_calls, order_fail;
static OMX_ERRORTYPE order_extension(OMX_HANDLETYPE h, OMX_STRING name, OMX_INDEXTYPE *index) {
    (void)h;
    assert(order_calls++ == 0);
    assert(!strcmp(name, "OMX.QCOM.index.config.video.DisplayPictureBuffer"));
    *index = (OMX_INDEXTYPE)0x7f001234;
    return order_fail == 1 ? OMX_ErrorUnsupportedIndex : OMX_ErrorNone;
}
static OMX_ERRORTYPE order_get(OMX_HANDLETYPE h, OMX_INDEXTYPE index, OMX_PTR data) {
    (void)h;
    assert(order_calls++ == 1 && (unsigned)index == 0x7f001234);
    /* Independent P5092 ABI vector: size, IL version, port, enable, order. */
    const OMX_U32 expected[] = {20, 0x101, 0, 0, 0};
    assert(!memcmp(data, expected, sizeof(expected)));
    /* Verify we preserve the driver's returned port rather than resetting it. */
    ((VPQcomDisplayPictureBuffer *)data)->nPortIndex = 1;
    return order_fail == 2 ? OMX_ErrorUndefined : OMX_ErrorNone;
}
static OMX_ERRORTYPE order_set(OMX_HANDLETYPE h, OMX_INDEXTYPE index, OMX_PTR data) {
    (void)h;
    assert(order_calls++ == 2 && (unsigned)index == 0x7f001234);
    const OMX_U32 expected[] = {20, 0x101, 1, 1, 1};
    assert(!memcmp(data, expected, sizeof(expected)));
    return order_fail == 3 ? OMX_ErrorUndefined : OMX_ErrorNone;
}
static void decoder_order_test(void) {
    OMX_COMPONENTTYPE component;
    INIT(component);
    component.GetExtensionIndex = order_extension;
    component.GetParameter = order_get;
    component.SetParameter = order_set;
    Decoder d;
    memset(&d, 0, sizeof(d));
    d.handle = &component;
    for (order_fail = 0; order_fail <= 3; ++order_fail) {
        order_calls = 0;
        assert((configure_decoder_order(&d) < 0) == (order_fail != 0));
        assert(order_calls == (order_fail ? order_fail : 3));
    }
    puts("P5092 decode-order ABI, driver fields and extension/get/set failures passed");
}
int main(void) {
    decoder_order_test();
    /* Captured cluster pause: 30 submitted, 26 decoded, all inputs returned.
     * Quiet retained pictures do not expire a session, but active/stuck input,
     * initial startup and explicit probes still have an output deadline. */
    assert(!cp_decoder_output_stalled(20, 10, 10, 1, 26, 0, 0));
    assert(cp_decoder_output_stalled(20, 10, 19, 1, 26, 0, 0));
    assert(cp_decoder_output_stalled(20, 10, 10, 1, 26, 1, 0));
    assert(cp_decoder_output_stalled(20, 10, 10, 1, 26, 0, 1));
    assert(cp_decoder_output_stalled(20, 10, 10, 1, 0, 0, 0));
    assert(cp_decoder_output_stalled(20, 10, 10, 0, 26, 0, 0));
    assert(!cp_decoder_output_stalled(20, 20, 20, 1, 26, 0, 0));
    shared_hold_test();
    wake_test();
    Decoder d;
    memset(&d, 0, sizeof(d));
    pthread_mutex_init(&d.lock, NULL);
    OMX_BUFFERHEADERTYPE a, b, c;
    INIT(a);
    INIT(b);
    INIT(c);
    d.count[1] = 3;
    d.slots[1][0].header = &a;
    d.slots[1][1].header = &b;
    d.slots[1][2].header = &c;
    for (unsigned i = 0; i < 3; ++i)
        d.slots[1][i].state = 1;
    assert(owned(&d, 1) == 3);
    assert(returned(&d, &c, 1) == OMX_ErrorNone);
    assert(returned(&d, &a, 1) == OMX_ErrorNone);
    assert(returned(&d, &b, 1) == OMX_ErrorNone);
    assert(!owned(&d, 1) && !d.error);
    assert(!newer_picture(&d)); /* Empty callbacks are not newer pictures. */
    b.nFilledLen = 10;
    assert(newer_picture(&d));
    b.nFilledLen = 0;
    assert(!newer_picture(&d));
    assert(slot_find(&d, 1, 2) == 2);
    assert(slot_find(&d, 1, 2) == 0);
    assert(slot_find(&d, 1, 2) == 1);
    assert(slot_find(&d, 1, 2) == -1); /* callback order, not buffer allocation order */
    /* A burst has to reach the newest picture without feeding input between
     * stale outputs. Callback order differs from allocation order. */
    a.nFilledLen = b.nFilledLen = c.nFilledLen = 10;
    for (unsigned j = 0; j < 3; ++j)
        d.slots[1][j].state = 1;
    returned(&d, &c, 1);
    returned(&d, &a, 1);
    returned(&d, &b, 1);
    unsigned skipped = 0;
    int latest = -1;
    for (unsigned j = 0; j < d.count[1]; ++j) {
        int slot = slot_find(&d, 1, 2);
        assert(slot >= 0);
        if (newer_picture(&d)) {
            ++skipped;
            continue;
        }
        latest = slot;
        break;
    }
    assert(skipped == 2 && latest == 1 && slot_find(&d, 1, 2) == -1);
    returned(&d, &b, 1);
    assert(d.error == OMX_ErrorUndefined);
    d.error = OMX_ErrorNone;
    d.waiting = 1;
    d.command = OMX_CommandPortDisable;
    d.parameter = 1;
    event(NULL, &d, OMX_EventCmdComplete, OMX_CommandPortEnable, 1, NULL);
    assert(!d.complete);
    event(NULL, &d, OMX_EventCmdComplete, OMX_CommandPortDisable, 0, NULL);
    assert(!d.complete);
    event(NULL, &d, OMX_EventCmdComplete, OMX_CommandPortDisable, 1, NULL);
    assert(d.complete);
    event(NULL, &d, OMX_EventPortSettingsChanged, 0, 0, NULL);
    assert(!d.changed);
    event(NULL, &d, OMX_EventPortSettingsChanged, 1, 0, NULL);
    assert(d.changed);
    event(NULL, &d, OMX_EventBufferFlag, 1, OMX_BUFFERFLAG_EOS, NULL);
    assert(d.eos);
    pthread_mutex_destroy(&d.lock);
    char path[] = "/tmp/vp-startup-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    assert(write(fd, "APV1\0\0\0\0", 8) == 8);
    close(fd);
    char *args[] = {"probe", path, "--display", NULL};
    expect_show = 1;
    display_fails = 1;
    assert(probe_main_unused(3, args) == 1 && open_calls == 1 && !load_calls && !close_calls);
    open_calls = 0;
    display_fails = 0;
    assert(probe_main_unused(3, args) == 1 && open_calls == 1 && load_calls == 1 &&
           close_calls == 1);
    open_calls = close_calls = load_calls = 0;
    expect_show = 0;
    assert(probe_main_unused(2, args) == 1 && !open_calls && load_calls == 1 && !close_calls);
    int source_pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, source_pair));
    char source_option[64];
    snprintf(source_option, sizeof(source_option), "--stream-fd=%d", source_pair[0]);
    char *source_args[] = {"probe", "--live", source_option, NULL};
    open_calls = close_calls = load_calls = 0;
    expect_show = 0;
    assert(probe_main_unused(3, source_args) == 1 && !open_calls && load_calls == 1 &&
           !close_calls);
    assert(fcntl(source_pair[0], F_GETFD, 0) < 0 && errno == EBADF);
    close(source_pair[1]);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, source_pair));
    snprintf(source_option, sizeof(source_option), "--stream-fd=%d", source_pair[0]);
    char *session_args[] = {"probe", "--live", source_option, "--seconds=0", NULL};
    load_calls = 0;
    assert(probe_main_unused(4, session_args) == 1 && load_calls == 1);
    assert(fcntl(source_pair[0], F_GETFD, 0) < 0 && errno == EBADF);
    close(source_pair[1]);
    char *bounded_args[] = {"probe", path, "--seconds=0", NULL};
    load_calls = 0;
    assert(probe_main_unused(3, bounded_args) == 2 && !load_calls);
    bounded_args[1] = "--live";
    assert(probe_main_unused(3, bounded_args) == 2 && !load_calls);
    bounded_args[2] = "--seconds=";
    assert(probe_main_unused(3, bounded_args) == 2 && !load_calls);
    char *bad_source[] = {"probe", "--live", "--stream-fd=3", "--display", NULL};
    load_calls = 0;
    assert(probe_main_unused(4, bad_source) == 2 && !load_calls);
    bad_source[3] = "--ipc-fd=4";
    assert(probe_main_unused(4, bad_source) == 2 && !load_calls);
    bad_source[3] = "--stream-fd=4";
    assert(probe_main_unused(4, bad_source) == 2 && !load_calls);
    bad_source[2] = "--stream-fd=";
    assert(probe_main_unused(3, bad_source) == 2 && !load_calls);
    bad_source[2] = "--stream-fd=9999999999999999999999";
    assert(probe_main_unused(3, bad_source) == 2 && !load_calls);
    bad_source[1] = path;
    bad_source[2] = "--stream-fd=3";
    assert(probe_main_unused(3, bad_source) == 2 && !load_calls);
    unlink(path);
    alarm(0);
    puts("Startup: graphics before OMX load; failed graphics never loads OMX; load failure closes "
         "graphics; decode-only skips EGL");
    puts("OMX callback ownership, output ordering, command matching, settings/EOS events passed");
}
