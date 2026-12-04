/* Cover-art conversion ported from LuKa's dio_manager hook. See README.md. */
#define _POSIX_C_SOURCE 200809L
#include "carplay_coverart.h"
#include "coverart_transfer.h"
#include "jpeg_safety.h"
#include "coverart_image.h"
#include "../../common/async_log.h"
#include "../../common/wireless_file.h"
#include "../dsicarplay/dsicarplay_provider.h"
#include <zlib.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#define STBI_MAX_DIMENSIONS 4096
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_GIF
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_NO_TGA
#define STBI_NO_BMP
#include "../../../third_party/stb/stb_image.h"
#ifndef COVERART_DIR
#define COVERART_DIR "/var/app/icab/tmp"
#endif
#define COVERART_FILE COVERART_DIR "/coverart.png"
#define COVERART_SLOT_COUNT 2u
#define COVERART_PATH_BYTES 256u
#define COVERART_SLOT_NAME_BYTES 64u
#define OUTPUT_WIDTH 256
#define OUTPUT_HEIGHT 256
#define COVERART_MAX_PIXELS (8u * 1024u * 1024u)
#define COVERART_WORKER_DRAIN_MS 1000u
#define COVERART_TRANSFER_LOG_LIMIT 32u
#define COVERART_REPLY_QUEUE_SIZE 32u
struct coverart_reply {
    uint8_t session, id, opcode;
};
struct carplay_coverart {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_t thread;
    coverart_stream_t stream; /* accessed by receiver thread only */
    uint8_t *pending;
    size_t pending_len;
    uint64_t generation, pending_generation, epoch;
    struct dsicarplay_provider *dsi;
    uint32_t last_crc;
    unsigned stopping, exited, have_crc;
    unsigned transfer_logs;
    struct coverart_reply replies[COVERART_REPLY_QUEUE_SIZE];
    unsigned reply_head, reply_count;
    unsigned slot;
};
/* Caller holds the worker mutex. Protocol replies never run on the decode thread. */
static void queue_reply(struct carplay_coverart *c, unsigned session, unsigned id,
                        unsigned opcode) {
    if (c->reply_count == COVERART_REPLY_QUEUE_SIZE) {
        cp_log_puts("coverart stage=reply_dropped reason=queue_full");
        return;
    }
    unsigned at = (c->reply_head + c->reply_count++) % COVERART_REPLY_QUEUE_SIZE;
    c->replies[at].session = (uint8_t)session;
    c->replies[at].id = (uint8_t)id;
    c->replies[at].opcode = (uint8_t)opcode;
}
static const char *transfer_result_name(enum coverart_transfer_result result) {
    switch (result) {
    case COVERART_FEED_PENDING:
        return "pending";
    case COVERART_FEED_SETUP:
        return "setup";
    case COVERART_FEED_COMPLETE:
        return "complete";
    case COVERART_FEED_STATUS:
        return "status";
    case COVERART_FEED_SHORT_HEADER:
        return "short_header";
    case COVERART_FEED_SETUP_TYPE:
        return "setup_type";
    case COVERART_FEED_SIZE_LIMIT:
        return "size_limit";
    case COVERART_FEED_UNKNOWN_OPCODE:
        return "unknown_opcode";
    case COVERART_FEED_REJECTED_SETUP:
        return "rejected_setup";
    case COVERART_FEED_NO_FIRST:
        return "no_first";
    case COVERART_FEED_SIZE_OVERFLOW:
        return "size_overflow";
    case COVERART_FEED_ALLOCATION:
        return "allocation";
    case COVERART_FEED_SIGNATURE:
        return "signature";
    case COVERART_FEED_INCOMPLETE_OR_STALE:
        return "incomplete_or_stale";
    }
    return "unknown";
}
int carplay_coverart_reply(void *opaque, unsigned *session,
                           unsigned char out[IAP2_FILE_HEADER_BYTES]) {
    struct carplay_coverart *c = opaque;
    if (!c) {
        return 0;
    }
    pthread_mutex_lock(&c->mutex);
    int have = c->reply_count && !c->stopping;
    if (have) {
        struct coverart_reply *reply = &c->replies[c->reply_head];
        *session = reply->session;
        out[IAP2_FILE_ID_OFFSET] = reply->id;
        out[IAP2_FILE_OPCODE_OFFSET] = reply->opcode;
        c->reply_head = (c->reply_head + 1) % COVERART_REPLY_QUEUE_SIZE;
        --c->reply_count;
    }
    pthread_mutex_unlock(&c->mutex);
    return have;
}
/* Nearest-neighbor resize RGB with optional vertical flip */
static void resize_rgb(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh, int flip) {
    for (int y = 0; y < dh; y++) {
        int sy = y * sh / dh;
        int src_y = flip ? (sh - 1 - sy) : sy;
        const uint8_t *src_row = src + src_y * sw * COVERART_RGB_CHANNELS;
        uint8_t *dst_row = dst + y * dw * COVERART_RGB_CHANNELS;
        for (int x = 0; x < dw; x++) {
            int sx = x * sw / dw;
            const uint8_t *p = src_row + sx * COVERART_RGB_CHANNELS;
            dst_row[x * COVERART_RGB_CHANNELS + 0] = p[0];
            dst_row[x * COVERART_RGB_CHANNELS + 1] = p[1];
            dst_row[x * COVERART_RGB_CHANNELS + 2] = p[2];
        }
    }
}

/* Contain resize into dst canvas with black background */
static int resize_rgb_contain(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh,
                              int flip) {
    if (!src || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) {
        return 0;
    }

    memset(dst, 0, (size_t)dw * dh * COVERART_RGB_CHANNELS);

    double sx = (double)dw / (double)sw;
    double sy = (double)dh / (double)sh;
    double scale = (sx < sy) ? sx : sy;

    int nw = (int)(sw * scale + 0.5);
    int nh = (int)(sh * scale + 0.5);
    if (nw < 1) {
        nw = 1;
    }
    if (nh < 1) {
        nh = 1;
    }
    if (nw > dw) {
        nw = dw;
    }
    if (nh > dh) {
        nh = dh;
    }

    uint8_t *tmp = (uint8_t *)malloc((size_t)nw * nh * COVERART_RGB_CHANNELS);
    if (!tmp) {
        return 0;
    }

    resize_rgb(src, sw, sh, tmp, nw, nh, flip);

    int x0 = (dw - nw) / 2;
    int y0 = (dh - nh) / 2;

    for (int y = 0; y < nh; y++) {
        uint8_t *dst_row = dst + ((y0 + y) * dw + x0) * COVERART_RGB_CHANNELS;
        const uint8_t *src_row = tmp + y * nw * COVERART_RGB_CHANNELS;
        memcpy(dst_row, src_row, (size_t)nw * COVERART_RGB_CHANNELS);
    }

    free(tmp);
    return 1;
}

static void png_u32(uint8_t *p, uint32_t n) {
    p[0] = (uint8_t)(n >> 24);
    p[1] = (uint8_t)(n >> 16);
    p[2] = (uint8_t)(n >> 8);
    p[3] = (uint8_t)n;
}
static size_t png_chunk(uint8_t *p, const char *type, const uint8_t *data, size_t n) {
    png_u32(p, (uint32_t)n);
    memcpy(p + COVERART_PNG_LENGTH_BYTES, type, COVERART_PNG_TYPE_BYTES);
    if (n) {
        memcpy(p + COVERART_PNG_LENGTH_BYTES + COVERART_PNG_TYPE_BYTES, data, n);
    }
    uLong crc = crc32(0, (const Bytef *)type, COVERART_PNG_TYPE_BYTES);
    if (n) {
        crc = crc32(crc, data, (uInt)n);
    }
    png_u32(p + COVERART_PNG_LENGTH_BYTES + COVERART_PNG_TYPE_BYTES + n, (uint32_t)crc);
    return COVERART_PNG_LENGTH_BYTES + COVERART_PNG_TYPE_BYTES + n + COVERART_PNG_CRC_BYTES;
}
/* Encode the fixed RGB image using PNG filter-none and a bounded zlib buffer. */
static int build_png(const uint8_t *rgb, int w, int h, uint8_t **out_data, size_t *out_len) {
    size_t stride = (size_t)w * COVERART_RGB_CHANNELS + 1, raw_len = stride * (size_t)h;
    uint8_t *raw = malloc(raw_len);
    uLongf compressed_len = compressBound((uLong)raw_len);
    size_t chunk_overhead =
        COVERART_PNG_LENGTH_BYTES + COVERART_PNG_TYPE_BYTES + COVERART_PNG_CRC_BYTES;
    uint8_t *out = malloc(COVERART_PNG_SIGNATURE_BYTES + COVERART_PNG_IHDR_BYTES +
                          chunk_overhead * 3 + compressed_len);
    uint8_t *compressed = malloc(compressed_len);
    if (!raw || !out || !compressed) {
        free(raw);
        free(out);
        free(compressed);
        return -1;
    }
    for (int y = 0; y < h; ++y) {
        raw[(size_t)y * stride] = COVERART_PNG_FILTER_NONE;
        memcpy(raw + (size_t)y * stride + 1, rgb + (size_t)y * (stride - 1), stride - 1);
    }
    int ok = compress2(compressed, &compressed_len, raw, (uLong)raw_len, Z_BEST_SPEED) == Z_OK;
    free(raw);
    if (!ok) {
        free(out);
        free(compressed);
        return -1;
    }
    const uint8_t signature[] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
    uint8_t ihdr[COVERART_PNG_IHDR_BYTES] = {0};
    png_u32(ihdr, (uint32_t)w);
    png_u32(ihdr + COVERART_PNG_LENGTH_BYTES, (uint32_t)h);
    ihdr[COVERART_PNG_LENGTH_BYTES * 2] = COVERART_PNG_DEPTH;
    ihdr[COVERART_PNG_LENGTH_BYTES * 2 + 1] = COVERART_PNG_TRUECOLOR;
    memcpy(out, signature, sizeof(signature));
    size_t n = sizeof(signature);
    n += png_chunk(out + n, "IHDR", ihdr, sizeof(ihdr));
    n += png_chunk(out + n, "IDAT", compressed, compressed_len);
    n += png_chunk(out + n, "IEND", NULL, 0);
    free(compressed);
    *out_data = out;
    *out_len = n;
    return 0;
}
static int convert(const uint8_t *data, size_t len, uint8_t **png, size_t *png_len) {
    int w, h, channels;
    if (!len || len > COVERART_STREAM_MAX_FILE ||
        !stbi_info_from_memory(data, (int)len, &w, &h, &channels) ||
        !coverart_image_dimensions_safe(w, h, STBI_MAX_DIMENSIONS, COVERART_MAX_PIXELS)) {
        return 0;
    }
    stbi_set_flip_vertically_on_load(0);
    uint8_t *rgb = stbi_load_from_memory(data, (int)len, &w, &h, &channels, COVERART_RGB_CHANNELS);
    if (!rgb) {
        return 0;
    }
    uint8_t *resized = malloc(OUTPUT_WIDTH * OUTPUT_HEIGHT * COVERART_RGB_CHANNELS);
    int ok = resized && resize_rgb_contain(rgb, w, h, resized, OUTPUT_WIDTH, OUTPUT_HEIGHT,
                                           coverart_jpeg_orientation(data, len) ==
                                               COVERART_EXIF_FLIP_VERTICAL);
    stbi_image_free(rgb);
    if (ok) {
        ok = build_png(resized, OUTPUT_WIDTH, OUTPUT_HEIGHT, png, png_len) == 0;
    }
    free(resized);
    return ok;
}
static void *worker(void *opaque) {
    struct carplay_coverart *c = opaque;
    char temporary[COVERART_PATH_BYTES];
    snprintf(temporary, sizeof(temporary), COVERART_FILE ".%ld.tmp", (long)getpid());
    pthread_mutex_lock(&c->mutex);
    for (;;) {
        while (!c->pending && !c->stopping) {
            pthread_cond_wait(&c->condition, &c->mutex);
        }
        if (c->stopping) {
            break;
        }
        uint8_t *data = c->pending, *png = NULL;
        size_t len = c->pending_len, png_len = 0;
        uint64_t generation = c->pending_generation;
        c->pending = NULL;
        c->pending_len = 0;
        uint32_t crc = (uint32_t)crc32(0, data, (uInt)len);
        int duplicate = c->have_crc && c->last_crc == crc;
        unsigned next_slot = (c->slot + 1) % COVERART_SLOT_COUNT;
        char new_path[COVERART_PATH_BYTES], old_path[COVERART_PATH_BYTES];
        char target[COVERART_SLOT_NAME_BYTES];
        snprintf(target, sizeof(target), "coverart_%u.png", next_slot);
        snprintf(new_path, sizeof(new_path), COVERART_DIR "/%s", target);
        snprintf(old_path, sizeof(old_path), COVERART_DIR "/coverart_%u.png", c->slot);
        pthread_mutex_unlock(&c->mutex);
        int ok = !duplicate && convert(data, len, &png, &png_len);
        free(data);
        struct wf_error error;
        if (ok) {
            ok = unlink(new_path) == 0 || errno == ENOENT;
            if (!ok) {
                cp_log_printf("coverart stage=file_failed operation=unlink_slot errno=%d\n", errno);
            }
            if (ok) {
                ok = wf_new(new_path, png, png_len, 0644, 0, &error);
                if (!ok) {
                    cp_log_printf("coverart stage=file_failed operation=%s errno=%d\n",
                                  error.operation, error.number);
                }
            }
        }
        free(png);
        pthread_mutex_lock(&c->mutex);
        /* A reset may run while decoding/writing. Commit and notify together
         * only while the originating session still owns this generation. */
        if (ok && !c->stopping && generation == c->generation) {
            unlink(temporary);
            int swapped = symlink(target, temporary) == 0;
            if (!swapped) {
                cp_log_printf("coverart stage=file_failed operation=symlink errno=%d\n", errno);
            }
            if (swapped) {
                swapped = rename(temporary, COVERART_FILE) == 0;
                if (!swapped) {
                    cp_log_printf("coverart stage=file_failed operation=rename_symlink errno=%d\n",
                                  errno);
                }
            }
            if (swapped) {
                c->slot = next_slot;
                if (unlink(old_path) && errno != ENOENT) {
                    cp_log_printf("coverart stage=file_failed operation=unlink_old_slot errno=%d\n",
                                  errno);
                }
                c->last_crc = crc;
                c->have_crc = 1;
                int published = dsicarplay_coverart_update(c->dsi, c->epoch, COVERART_FILE, crc);
                cp_log_printf("coverart stage=dsi_cache epoch=%llu accepted=%d\n",
                              (unsigned long long)c->epoch, published);
                cp_log_printf("coverart stage=published generation=%llu crc=%08x bytes=%lu\n",
                              (unsigned long long)generation, crc, (unsigned long)png_len);
                ok = 0; /* the new slot is now published; retain it */
            }
        } else if (!c->stopping && generation == c->generation) {
            if (!duplicate) {
                cp_log_puts("coverart stage=rejected reason=decode_or_file");
            }
        }
        unlink(temporary);
        if (ok) {
            unlink(new_path); /* fully written, but stale or swap failed */
        }
    }
    c->exited = 1;
    pthread_cond_broadcast(&c->condition);
    pthread_mutex_unlock(&c->mutex);
    return NULL;
}
struct carplay_coverart *carplay_coverart_start(struct dsicarplay_provider *dsi) {
    if (!dsi) {
        return NULL;
    }
    struct stat st;
    /* P5092 cannot create directories. The user confirmed the writable ICAB
     * cache directory exists; its former /37 subdirectory does not. */
    if (stat(COVERART_DIR, &st) || !S_ISDIR(st.st_mode)) {
        cp_log_puts("coverart stage=disabled reason=existing_directory_missing");
        return NULL;
    }
    struct carplay_coverart *c = calloc(1, sizeof(*c));
    if (!c) {
        return NULL;
    }
    int rc = pthread_mutex_init(&c->mutex, NULL);
    if (rc) {
        free(c);
        return NULL;
    }
    rc = pthread_cond_init(&c->condition, NULL);
    if (rc) {
        pthread_mutex_destroy(&c->mutex);
        free(c);
        return NULL;
    }
    c->generation = 1;
    c->dsi = dsi;
    /* On process restart, never write into the slot used by a retained link. */
    char target[COVERART_SLOT_NAME_BYTES];
    ssize_t target_bytes = readlink(COVERART_FILE, target, sizeof(target) - 1);
    if (target_bytes > 0) {
        target[target_bytes] = 0;
        if (!strcmp(target, "coverart_1.png")) {
            c->slot = 1;
        }
    }
    rc = pthread_create(&c->thread, NULL, worker, c);
    if (rc) {
        cp_log_printf("coverart stage=disabled reason=worker_create rc=%d\n", rc);
        goto fail;
    }
    cp_log_printf("coverart stage=ready directory=%s\n", COVERART_DIR);
    return c;
fail:
    pthread_cond_destroy(&c->condition);
    pthread_mutex_destroy(&c->mutex);
    free(c);
    return NULL;
}
void carplay_coverart_data(void *opaque, unsigned session, const unsigned char *p, size_t n) {
    struct carplay_coverart *c = opaque;
    uint8_t *image;
    size_t len;
    if (!c) {
        return;
    }
    uint64_t expected = 0;
    size_t received = 0;
    if (p && n >= IAP2_FILE_HEADER_BYTES) {
        const coverart_file_t *file = &c->stream.files[p[IAP2_FILE_ID_OFFSET]];
        expected = file->expected;
        received = file->len;
    }
    enum coverart_transfer_result result =
        coverart_transfer_feed(&c->stream, (uint8_t)session, p, n, &image, &len);
    if (result != COVERART_FEED_PENDING && c->transfer_logs < COVERART_TRANSFER_LOG_LIMIT) {
        ++c->transfer_logs;
        cp_log_printf("coverart stage=transfer session=%u id=%u opcode=%u bytes=%lu "
                      "result=%s image_bytes=%lu expected_bytes=%llu received_before=%lu\n",
                      session, p && n >= IAP2_FILE_HEADER_BYTES ? p[IAP2_FILE_ID_OFFSET] : 0,
                      p && n >= IAP2_FILE_HEADER_BYTES ? p[IAP2_FILE_OPCODE_OFFSET] : 0,
                      (unsigned long)n, transfer_result_name(result),
                      (unsigned long)(image ? len : 0),
                      (unsigned long long)(result == COVERART_FEED_SETUP
                                               ? c->stream.files[p[IAP2_FILE_ID_OFFSET]].expected
                                               : expected),
                      (unsigned long)received);
    }
    pthread_mutex_lock(&c->mutex);
    if (p && n >= IAP2_FILE_HEADER_BYTES) {
        if (result == COVERART_FEED_SETUP) {
            queue_reply(c, session, p[IAP2_FILE_ID_OFFSET], IAP2_FILE_START);
        } else if (result >= COVERART_FEED_SHORT_HEADER) {
            queue_reply(c, session, p[IAP2_FILE_ID_OFFSET], IAP2_FILE_CANCEL);
        }
    }
    if (!image) {
        pthread_mutex_unlock(&c->mutex);
        return;
    }
    /* Complete the received transfer before waking the image worker. Decode,
     * cache publication and coalescing cannot revise this protocol outcome. */
    queue_reply(c, session, p[IAP2_FILE_ID_OFFSET], IAP2_FILE_SUCCESS);
    free(c->pending);
    c->pending = image;
    c->pending_len = len;
    c->pending_generation = c->generation;
    pthread_cond_signal(&c->condition);
    pthread_mutex_unlock(&c->mutex);
}
void carplay_coverart_reset(struct carplay_coverart *c) {
    if (!c) {
        return;
    }
    coverart_transfer_reset(&c->stream);
    c->transfer_logs = 0;
    pthread_mutex_lock(&c->mutex);
    c->reply_head = c->reply_count = 0;
    ++c->generation;
    free(c->pending);
    c->pending = NULL;
    c->pending_len = 0;
    c->have_crc = 0;
    (void)dsicarplay_coverart_update(c->dsi, c->epoch, NULL, 0);
    c->epoch = 0;
    pthread_mutex_unlock(&c->mutex);
}
void carplay_coverart_begin(struct carplay_coverart *c, uint64_t epoch) {
    if (!c) {
        return;
    }
    carplay_coverart_reset(c);
    pthread_mutex_lock(&c->mutex);
    c->epoch = epoch;
    pthread_mutex_unlock(&c->mutex);
}
void carplay_coverart_stop(struct carplay_coverart *c) {
    if (!c) {
        return;
    }
    carplay_coverart_reset(c);
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += COVERART_WORKER_DRAIN_MS / 1000u;
    pthread_mutex_lock(&c->mutex);
    c->stopping = 1;
    pthread_cond_signal(&c->condition);
    int rc = 0;
    while (!c->exited && !rc) {
        rc = pthread_cond_timedwait(&c->condition, &c->mutex, &deadline);
    }
    int exited = c->exited;
    pthread_mutex_unlock(&c->mutex);
    if (!exited) {
        /* Final process exit: retain storage for a late worker, with publication
         * disabled. It owns no receiver/COMM pointers. */
        cp_log_puts("coverart stage=shutdown_deferred");
        return;
    }
    pthread_join(c->thread, NULL);
    pthread_cond_destroy(&c->condition);
    pthread_mutex_destroy(&c->mutex);
    free(c);
}
