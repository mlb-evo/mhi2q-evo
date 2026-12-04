#include "screen_parser.h"
#include "media_log.h"
int vs_screen_parser_feed(VSScreenParser *p, const uint8_t *data, size_t size) {
    if (!p || (!data && size) || p->failed)
        return -1;
    while (size) {
        size_t n;
        if (p->used < VS_SCREEN_HEADER_BYTES) {
            n = VS_SCREEN_HEADER_BYTES - p->used;
            if (n > size)
                n = size;
            memcpy(p->header + p->used, data, n);
            p->used += n;
            data += n;
            size -= n;
            if (p->used != VS_SCREEN_HEADER_BYTES)
                continue;
            p->body_size = (uint32_t)p->header[0] | (uint32_t)p->header[1] << 8 |
                           (uint32_t)p->header[2] << 16 | (uint32_t)p->header[3] << 24;
            p->opcode = p->header[CV_FRAME_KIND_OFFSET];
            if (p->body_size > VS_SCREEN_BODY_LIMIT_BYTES) {
                p->failed = 1;
                return -1;
            }
            p->remaining = p->body_size;
            if (p->message && p->body_size) {
                p->body = malloc(p->body_size);
                if (!p->body) {
                    p->failed = 1;
                    return -1;
                }
            }
        }
        n = p->remaining;
        if (n > size)
            n = size;
        if (p->body && n)
            memcpy(p->body + p->body_size - p->remaining, data, n);
        data += n;
        size -= n;
        p->remaining -= (uint32_t)n;
        if (!p->remaining) {
            int error = p->message ? p->message(p->context, p->header, p->body, p->body_size) : 0;
            if (p->body) {
                vs_secure_wipe(p->body, p->body_size);
                free(p->body);
                p->body = NULL;
            }
            if (error) {
                p->failed = 1;
                return -1;
            }
            ++p->messages;
            p->bytes += p->body_size;
            if (p->opcode == CV_FRAME_VIDEO)
                ++p->video;
            if (p->opcode == CV_FRAME_CONFIG)
                ++p->config;
            p->used = 0;
        }
    }
    return 0;
}

void vs_screen_parser_finish(VSScreenParser *p) {
    if (p->body) {
        vs_secure_wipe(p->body, p->body_size);
        free(p->body);
    }
    memset(p, 0, sizeof(*p));
}
