#ifndef VS_SCREEN_PARSER_H
#define VS_SCREEN_PARSER_H
#include "video_pipeline.h"
/* Bounded framing; optional complete-message consumer. No display output. */
#define VS_SCREEN_HEADER_BYTES CV_FRAME_HEADER_BYTES
#define VS_SCREEN_BODY_LIMIT_BYTES CV_FRAME_LIMIT
typedef struct {
    uint8_t header[VS_SCREEN_HEADER_BYTES];
    size_t used;
    uint32_t remaining, body_size;
    uint64_t messages, video, config, bytes;
    unsigned opcode;
    int failed;
    uint8_t *body;
    int (*message)(void *, const uint8_t *, uint8_t *, size_t);
    void *context;
} VSScreenParser;
int vs_screen_parser_feed(VSScreenParser *, const uint8_t *, size_t)
    __attribute__((visibility("hidden")));
void vs_screen_parser_finish(VSScreenParser *);
#endif
