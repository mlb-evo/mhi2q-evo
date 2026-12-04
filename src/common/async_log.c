#include "async_log.h"
#include <pthread.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <fcntl.h>
#define RECORDS 64
#define BYTES 4096
static struct {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    pthread_t thread;
    char lines[RECORDS][BYTES];
    unsigned sizes[RECORDS], head, count, peak;
    int fd, closing, done, started;
    const char *tag;
} queue = {.lock = PTHREAD_MUTEX_INITIALIZER, .ready = PTHREAD_COND_INITIALIZER};
static volatile unsigned dropped;
static volatile unsigned write_max_ms;
unsigned cp_log_dropped(void) {
    return __sync_fetch_and_add(&dropped, 0);
}
static int output(const char *s, size_t n) {
    struct timespec start = {0}, end = {0};
    clock_gettime(CLOCK_MONOTONIC, &start);
    int result = 0;
    while (n) {
        ssize_t used = write(queue.fd, s, n);
        if (used < 0 && errno == EINTR)
            continue;
        if (used <= 0) {
            result = -1;
            break;
        }
        s += used;
        n -= (size_t)used;
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    double elapsed =
        (end.tv_sec - start.tv_sec) * 1000.0 + (end.tv_nsec - start.tv_nsec) / 1000000.0;
    if (elapsed > write_max_ms)
        __sync_lock_test_and_set(&write_max_ms, (unsigned)elapsed);
    return result;
}
static void *writer(void *unused) {
    (void)unused;
    unsigned reported = 0;
    for (;;) {
        char line[BYTES];
        unsigned size;
        pthread_mutex_lock(&queue.lock);
        while (!queue.count && !queue.closing)
            pthread_cond_wait(&queue.ready, &queue.lock);
        if (!queue.count && queue.closing) {
            queue.done = 1;
            pthread_cond_broadcast(&queue.ready);
            pthread_mutex_unlock(&queue.lock);
            return NULL;
        }
        size = queue.sizes[queue.head];
        memcpy(line, queue.lines[queue.head], size);
        queue.head = (queue.head + 1) % RECORDS;
        --queue.count;
        pthread_mutex_unlock(&queue.lock);
        /* No queue lock during potentially slow filesystem IO. */
        if (output(line, size))
            __sync_fetch_and_add(&dropped, 1);
        unsigned total = cp_log_dropped();
        if (total != reported) {
            int n = snprintf(line, sizeof(line),
                             "%s async-log dropped-total=%u capacity=%u record-bytes=%u\n",
                             queue.tag, total, RECORDS, BYTES);
            if (!output(line, (size_t)n))
                reported = total;
        }
    }
}
int cp_log_start(int fd, const char *tag) {
    if (!tag)
        return -1;
    if (queue.started)
        return fd == queue.fd && !strcmp(tag, queue.tag) ? 0 : -1;
    if (queue.closing && !queue.done)
        return -1;
    /* Separate processes can share a log path. Append each record rather than
     * maintaining independent offsets that overwrite or leave holes. */
    struct stat st;
    if (fstat(fd, &st))
        return -1;
    if (S_ISREG(st.st_mode)) {
        int flags = fcntl(fd, F_GETFL);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_APPEND) < 0)
            return -1;
    }
    queue.fd = fd;
    queue.tag = tag;
    queue.closing = queue.done = 0;
    queue.head = queue.count = queue.peak = 0;
    int thread_error = pthread_create(&queue.thread, NULL, writer, NULL);
    if (thread_error) {
        errno = thread_error;
        return -1;
    }
    queue.started = 1;
    return 0;
}
static int enqueue(const char *line, int n) {
    if (n < 0 || n >= BYTES) {
        __sync_fetch_and_add(&dropped, 1);
        return -1;
    }
    /* Serialize only bounded copies/counters. The writer never holds this
     * mutex during IO, so transient contention cannot discard normal logs. */
    pthread_mutex_lock(&queue.lock);
    if (queue.closing || queue.count == RECORDS) {
        pthread_mutex_unlock(&queue.lock);
        __sync_fetch_and_add(&dropped, 1);
        return -1;
    }
    unsigned slot = (queue.head + queue.count) % RECORDS;
    memcpy(queue.lines[slot], line, (size_t)n);
    queue.sizes[slot] = (unsigned)n;
    ++queue.count;
    if (queue.count > queue.peak)
        queue.peak = queue.count;
    pthread_cond_signal(&queue.ready);
    pthread_mutex_unlock(&queue.lock);
    return n;
}
int cp_log_vprintf(const char *format, va_list args) {
    int saved = errno;
    char line[BYTES];
    int n = vsnprintf(line, sizeof(line), format, args);
    int result = enqueue(line, n);
    errno = saved;
    return result;
}
int cp_log_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    int result = cp_log_vprintf(format, args);
    va_end(args);
    return result;
}
int cp_log_puts(const char *line) {
    return cp_log_printf("%s\n", line);
}
int cp_log_module(const char *module, const char *format, ...) {
    int saved = errno;
    char line[BYTES];
    int prefix = snprintf(line, sizeof(line), "%s ", module);
    int n = -1;
    if (prefix >= 0 && prefix < BYTES - 1) {
        va_list args;
        va_start(args, format);
        int body = vsnprintf(line + prefix, sizeof(line) - prefix, format, args);
        va_end(args);
        if (body >= 0 && body < BYTES - prefix - 1) {
            n = prefix + body;
            line[n++] = '\n';
        }
    }
    int result = enqueue(line, n);
    errno = saved;
    return result;
}
void cp_log_stop(void) {
    if (!queue.started)
        return;
    pthread_mutex_lock(&queue.lock);
    unsigned peak = queue.peak;
    pthread_mutex_unlock(&queue.lock);
    cp_log_printf("%s async-log shutdown dropped-total=%u queue-peak=%u write-max-ms=%u\n",
                  queue.tag, cp_log_dropped(), peak, __sync_fetch_and_add(&write_max_ms, 0));
    struct timeval now;
    gettimeofday(&now, NULL);
    struct timespec until = {now.tv_sec, (long)now.tv_usec * 1000 + 300000000};
    if (until.tv_nsec >= 1000000000) {
        ++until.tv_sec;
        until.tv_nsec -= 1000000000;
    }
    pthread_mutex_lock(&queue.lock);
    queue.closing = 1;
    pthread_cond_broadcast(&queue.ready);
    while (!queue.done)
        if (pthread_cond_timedwait(&queue.ready, &queue.lock, &until))
            break;
    int done = queue.done;
    pthread_mutex_unlock(&queue.lock);
    if (done)
        pthread_join(queue.thread, NULL);
    else
        pthread_detach(queue.thread);
    /* Static storage survives a blocked writer until process exit. No cancellation. */
    queue.started = 0;
}
