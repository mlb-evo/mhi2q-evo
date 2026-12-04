#define _POSIX_C_SOURCE 200809L
#include "../src/common/wireless_file.h"
#include "../src/carplay_manager/dsicarplay/dsicarplay_provider.h"
#include <pthread.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
/* Pause the real temporary-file writer after a successful write. This creates
 * a deterministic session-reset race without hooks in production code. */
static pthread_mutex_t test_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t test_condition = PTHREAD_COND_INITIALIZER;
static unsigned pause_write, reached_write, release_write, notices;
static unsigned fail_symlink, fail_rename, worker_idle;
/* Observe the worker returning to its wait after all decode/publication work. */
static int test_worker_wait(pthread_cond_t *condition, pthread_mutex_t *mutex) {
    pthread_mutex_lock(&test_mutex);
    ++worker_idle;
    pthread_cond_broadcast(&test_condition);
    pthread_mutex_unlock(&test_mutex);
    return pthread_cond_wait(condition, mutex);
}
static int test_symlink(const char *target, const char *path) {
    if (fail_symlink) {
        errno = EIO;
        return -1;
    }
    return symlink(target, path);
}
static int test_rename(const char *from, const char *to) {
    if (fail_rename) {
        errno = EXDEV;
        return -1;
    }
    return rename(from, to);
}
static int test_new(const char *path, const unsigned char *data, size_t n, unsigned mode,
                    int durable, struct wf_error *e) {
    int ok = wf_new(path, data, n, mode, durable, e);
    pthread_mutex_lock(&test_mutex);
    if (pause_write) {
        reached_write = 1;
        pthread_cond_broadcast(&test_condition);
        while (!release_write)
            pthread_cond_wait(&test_condition, &test_mutex);
    }
    pthread_mutex_unlock(&test_mutex);
    return ok;
}
#define pthread_cond_wait test_worker_wait
#define wf_new test_new
#define symlink test_symlink
#define rename test_rename
#include "../src/carplay_manager/coverart/carplay_coverart.c"
#undef pthread_cond_wait
#undef wf_new
#undef symlink
#undef rename
int dsicarplay_coverart_update(struct dsicarplay_provider *dsi, uint64_t epoch, const char *path,
                               uint32_t id) {
    assert(dsi == (void *)1);
    if (!path)
        return 1;
    assert(epoch && !strcmp(path, COVERART_FILE));
    FILE *file = fopen(path, "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    long bytes = ftell(file);
    assert(bytes > 0 && bytes < 1024 * 1024);
    rewind(file);
    uint8_t *encoded = malloc((size_t)bytes);
    assert(encoded && fread(encoded, 1, (size_t)bytes, file) == (size_t)bytes);
    int width, height, channels;
    uint8_t *decoded = stbi_load_from_memory(encoded, (int)bytes, &width, &height, &channels, 3);
    assert(decoded && width == 256 && height == 256);
    stbi_image_free(decoded);
    free(encoded);
    assert(!fclose(file));
    (void)id;
    pthread_mutex_lock(&test_mutex);
    ++notices;
    pthread_cond_broadcast(&test_condition);
    pthread_mutex_unlock(&test_mutex);
    return 1;
}
static void wait_for(unsigned *value, unsigned minimum) {
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 5;
    pthread_mutex_lock(&test_mutex);
    while (*value < minimum)
        assert(!pthread_cond_timedwait(&test_condition, &test_mutex, &deadline));
    pthread_mutex_unlock(&test_mutex);
}
static void deliver(struct carplay_coverart *c, const uint8_t *png, size_t n) {
    uint8_t *p = malloc(n + 2);
    assert(p);
    p[0] = 1;
    p[1] = 0xc0;
    memcpy(p + 2, png, n);
    carplay_coverart_data(c, 17, p, n + 2);
    free(p);
}
static void wait_reply(struct carplay_coverart *c, unsigned *session, uint8_t reply[2]) {
    unsigned attempts = 0;
    struct timespec retry = {0, 1000000};
    while (!carplay_coverart_reply(c, session, reply)) {
        assert(++attempts < 5000);
        nanosleep(&retry, NULL);
    }
}
int main(void) {
    assert(!access(COVERART_DIR, W_OK));
    uint8_t rgb[] = {255, 0, 0, 0, 0, 255}, *png = NULL, *converted = NULL;
    size_t n, cn;
    assert(!build_png(rgb, 2, 1, &png, &n));
    assert(convert(png, n, &converted, &cn));
    int w, h, channels;
    uint8_t *pixels = stbi_load_from_memory(converted, (int)cn, &w, &h, &channels, 3);
    assert(pixels && w == 256 && h == 256);
    /* Aspect-ratio contain: black padding above, red/blue in the middle. */
    assert(!pixels[0] && !pixels[1] && !pixels[2]);
    assert(pixels[(128 * 256) * 3] == 255);
    assert(pixels[(128 * 256 + 255) * 3 + 2] == 255);
    stbi_image_free(pixels);
    free(converted);
    assert(!convert((const uint8_t *)"not an image", 12, &converted, &cn));
    struct carplay_coverart *c = carplay_coverart_start((void *)1);
    assert(c);
    carplay_coverart_begin(c, 123);
    const uint8_t setup[] = {129, 4, 0, 0, 0, 0, 0, 0, 0, 8};
    unsigned session = 0;
    uint8_t reply[2];
    carplay_coverart_data(c, 17, setup, sizeof(setup));
    assert(carplay_coverart_reply(c, &session, reply) && session == 17 && reply[0] == 129 &&
           reply[1] == 1); /* independent Start literal */
    wait_for(&worker_idle, 1);
    pause_write = 1;
    deliver(c, png, n);
    wait_for(&reached_write, 1);
    /* Success must be available while PNG writing is still blocked. */
    assert(carplay_coverart_reply(c, &session, reply) && session == 17 && reply[0] == 1 &&
           reply[1] == 5);
    assert(!notices && !carplay_coverart_reply(c, &session, reply));
    /* Coalescing received images cannot cancel an already acknowledged ID. */
    deliver(c, png, n);
    deliver(c, png, n);
    for (unsigned i = 0; i < 2; ++i) {
        assert(carplay_coverart_reply(c, &session, reply) && session == 17 && reply[0] == 1 &&
               reply[1] == 5);
    }
    assert(!carplay_coverart_reply(c, &session, reply));
    carplay_coverart_reset(c);
    assert(!c->epoch);
    assert(!carplay_coverart_reply(c, &session, reply));
    pthread_mutex_lock(&test_mutex);
    release_write = 1;
    pthread_cond_broadcast(&test_condition);
    pthread_mutex_unlock(&test_mutex);
    wait_for(&worker_idle, 2);
    /* Queue the same image in the new session. The old generation cannot
     * publish, and reset must not suppress an identical new-session CRC. */
    carplay_coverart_begin(c, 124);
    deliver(c, png, n);
    wait_for(&notices, 1);
    assert(!access(COVERART_FILE, R_OK));
    struct stat canonical;
    assert(!lstat(COVERART_FILE, &canonical) && S_ISLNK(canonical.st_mode));
    char target[64];
    ssize_t target_bytes = readlink(COVERART_FILE, target, sizeof(target) - 1);
    assert(target_bytes > 0);
    target[target_bytes] = 0;
    assert(!strcmp(target, "coverart_1.png"));
    assert(carplay_coverart_reply(c, &session, reply) && session == 17 && reply[0] == 1 &&
           reply[1] == 5); /* Already queued before PNG commit */
    wait_for(&worker_idle, 3);
    assert(!carplay_coverart_reply(c, &session, reply));
    const uint8_t malformed_setup[] = {129, 4, 0};
    carplay_coverart_data(c, 17, malformed_setup, sizeof(malformed_setup));
    assert(carplay_coverart_reply(c, &session, reply) && reply[0] == 129 && reply[1] == 2);
    carplay_coverart_begin(c, 125);
    deliver(c, png, n);
    wait_for(&notices, 2);
    target_bytes = readlink(COVERART_FILE, target, sizeof(target) - 1);
    assert(target_bytes > 0);
    target[target_bytes] = 0;
    assert(!strcmp(target, "coverart_0.png"));
    assert(access(COVERART_DIR "/coverart_1.png", F_OK));
    assert(carplay_coverart_reply(c, &session, reply) && reply[1] == 5);
    wait_for(&worker_idle, 4);
    /* A complete transfer is acknowledged even if local image decoding fails. */
    deliver(c, png, 8);
    wait_reply(c, &session, reply);
    assert(session == 17 && reply[0] == 1 && reply[1] == 5);
    wait_for(&worker_idle, 5);
    assert(notices == 2 && !carplay_coverart_reply(c, &session, reply));
    /* Failed link swap preserves the previous target and never publishes. */
    for (unsigned failure = 0; failure < 2; ++failure) {
        fail_symlink = failure == 0;
        fail_rename = failure == 1;
        carplay_coverart_begin(c, 126 + failure);
        deliver(c, png, n);
        wait_reply(c, &session, reply);
        assert(reply[1] == 5);
        wait_for(&worker_idle, 6 + failure);
        assert(notices == 2 && !carplay_coverart_reply(c, &session, reply));
        target_bytes = readlink(COVERART_FILE, target, sizeof(target) - 1);
        assert(target_bytes > 0);
        target[target_bytes] = 0;
        assert(!strcmp(target, "coverart_0.png"));
        assert(!access(COVERART_FILE, R_OK) && access(COVERART_DIR "/coverart_1.png", F_OK));
    }
    fail_symlink = fail_rename = 0;
    carplay_coverart_begin(c, 128);
    deliver(c, png, n);
    wait_for(&notices, 3);
    assert(carplay_coverart_reply(c, &session, reply) && reply[1] == 5);
    carplay_coverart_stop(c);
    /* Restart with slot1 retained: the next publication must use slot0. */
    c = carplay_coverart_start((void *)1);
    assert(c);
    carplay_coverart_begin(c, 129);
    deliver(c, png, n);
    wait_for(&notices, 4);
    assert(carplay_coverart_reply(c, &session, reply) && reply[1] == 5);
    target_bytes = readlink(COVERART_FILE, target, sizeof(target) - 1);
    assert(target_bytes > 0);
    target[target_bytes] = 0;
    assert(!strcmp(target, "coverart_0.png"));
    carplay_coverart_stop(c);
    assert(notices == 4);
    free(png);
    unlink(COVERART_FILE);
    unlink(COVERART_DIR "/coverart_0.png");
    puts("Cover art: real PNG decode/resize/atomic write, reset during write, identical session "
         "CRC PASS");
    return 0;
}
