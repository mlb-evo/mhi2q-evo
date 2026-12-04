#ifndef VS_APV_STREAM_H
#define VS_APV_STREAM_H
#include <stddef.h>
#include <stdint.h>
#include "../common/carplay_video/screen_protocol.h"
typedef struct VSAPVStream VSAPVStream;
VSAPVStream *vs_apv_stream_open(void (*)(void *, int), void *);
/* Consumes fd. A fresh decoder gets cached config and must wait for an IDR. */
int vs_apv_stream_attach_decoder(VSAPVStream *, int fd);
void vs_apv_stream_set_view_width(VSAPVStream *, unsigned) __attribute__((visibility("hidden")));
void vs_apv_stream_set_config(VSAPVStream *, const uint8_t *, size_t)
    __attribute__((visibility("hidden")));
void vs_apv_stream_send_frame(VSAPVStream *, const uint8_t *, size_t, int)
    __attribute__((visibility("hidden")));
void vs_apv_stream_close(VSAPVStream *) __attribute__((visibility("hidden")));
#endif
