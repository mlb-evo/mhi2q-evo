#ifndef VIDEO_PROBE_MEDIA_H
#define VIDEO_PROBE_MEDIA_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#define VP_QCOM_TILE 0x7f000004u
#define VP_LIMIT (8u * 1024u * 1024u)
typedef struct {
    FILE *file;
    int live, fd, ready_sent, view_supported, view_sent;
    uint8_t *pending, *result;
    size_t have, want;
    size_t remaining;
    unsigned nal_size;
    unsigned frames, area_width;
    uint8_t *config, *deferred_frame;
    size_t config_size, deferred_size;
    int config_sent;
} VPStream;
/* Packet: 1=config, 0=frame, -1=error, 2=EOF, 3=live packet pending. Output is borrowed Annex B
 * bytes, valid until the next call or close; do not free. */
int vp_stream_open(VPStream *, const char *);
int vp_stream_live(VPStream *, const char *);
/* Fresh/closed stream only. Consumes fd on success AND failure. Accepts only
 * a connected AF_UNIX SOCK_STREAM; no endpoint discovery or view controls. */
int vp_stream_from_fd(VPStream *, int);
int vp_stream_next(VPStream *, uint8_t **, size_t *);
int vp_stream_view(VPStream *, int);
void vp_stream_close(VPStream *);
#endif
