/* Deterministic cadence windows with the production enqueue and gating paths.
 * No decoder or head-unit timing is simulated as a performance measurement. */
#include "../src/common/async_log.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
static double fake_now = 10;
static unsigned reports;
static char report[2048];
static int test_clock(clockid_t id, struct timespec *t) {
    assert(id == CLOCK_MONOTONIC);
    t->tv_sec = (time_t)fake_now;
    t->tv_nsec = (long)((fake_now - t->tv_sec) * 1000000000);
    return 0;
}
int cp_log_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    int n = vsnprintf(report, sizeof(report), format, args);
    va_end(args);
    assert(n > 0 && (size_t)n < sizeof(report));
    ++reports;
    return n;
}
int cp_log_module(const char *module, const char *format, ...) {
    (void)module;
    (void)format;
    return 1;
}
#define clock_gettime test_clock
#include "../src/carplay_video_service/apv_stream.c"
#undef clock_gettime

static void complete(VSAPVStream *l, double at) {
    Packet *p = l->head;
    assert(p);
    delivered_packet(l, p, at);
    l->head = p->next;
    if (!l->head) {
        l->tail = NULL;
    }
    l->queued -= p->size;
    --l->records;
    free(p);
}
int main(void) {
    VSAPVStream l;
    memset(&l, 0, sizeof(l));
    assert(!pthread_mutex_init(&l.lock, NULL));
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, l.wake));
    l.client = -1;
    const uint8_t frame[] = {1};
    sample_delivery(&l, fake_now);
    assert(reports == 0); /* Do not emit windows before the first video frame. */
    vs_apv_stream_send_frame(&l, frame, sizeof(frame), 0);
    assert(l.received_frames == 1 && l.gated_frames == 1 && l.records == 0);
    sample_delivery(&l, 10.9);
    assert(reports == 0);
    sample_delivery(&l, 11);
    assert(reports == 1 && strstr(report, "fps-received=1.0 fps-enqueued=0.0 fps-delivered=0.0"));
    assert(strstr(report, "received=1 enqueued=0 delivered=0 gated=1"));
    l.client = l.wake[0];
    l.ready = l.need_idr = 1;
    l.config = (uint8_t *)frame;
    fake_now = 11.05;
    vs_apv_stream_send_frame(&l, frame, sizeof(frame), 0);
    assert(l.gated_frames == 1 && l.need_idr);
    fake_now = 11.1;
    vs_apv_stream_send_frame(&l, frame, sizeof(frame), 1);
    assert(!l.need_idr && l.accepted_frames == 1);
    fake_now = 11.2;
    vs_apv_stream_send_frame(&l, frame, sizeof(frame), 0);
    complete(&l, 11.3);
    complete(&l, 11.45);
    assert(l.delivered_frames == 2 && l.records == 0);
    assert(!enqueue(&l, CV_FRAME_CONFIG, frame, sizeof(frame)));
    complete(&l, 11.8);
    assert(l.delivered_frames == 2); /* Configuration is not a video frame. */
    fake_now = 11.9;
    vs_apv_stream_send_frame(&l, frame, sizeof(frame), 0);
    sample_delivery(&l, 12);
    assert(reports == 2 && strstr(report, "fps-received=4.0 fps-enqueued=3.0 fps-delivered=2.0"));
    assert(strstr(report, "received=4 enqueued=3 delivered=2 gated=1"));
    assert(strstr(report, "source-gap-max-ms=1050.00 delivery-age-max-ms=250.00"));
    assert(strstr(report, "queue-oldest-ms=100.00 queued-records=1"));
    sample_delivery(&l, 13);
    assert(reports == 3 && strstr(report, "fps-received=0.0 fps-enqueued=0.0 fps-delivered=0.0"));
    assert(strstr(report, "delivery-age-max-ms=0.00 queue-oldest-ms=1100.00"));
    /* Slow delivery can drain a previous window without new source frames. */
    complete(&l, 13.1);
    sample_delivery(&l, 14);
    assert(strstr(report, "received=0 enqueued=0 delivered=1 gated=0"));
    assert(strstr(report, "delivery-age-max-ms=1200.00 queue-oldest-ms=0.00"));
    clear_queue(&l);
    close(l.wake[0]);
    close(l.wake[1]);
    pthread_mutex_destroy(&l.lock);
    puts("APV cadence: source/gate/enqueue/delivery, config exclusion, idle and queue age passed");
    return 0;
}
