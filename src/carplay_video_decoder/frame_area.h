#ifndef VP_FRAME_AREA_H
#define VP_FRAME_AREA_H
#include <stdint.h>
#define VP_AREA_SLOTS 256
typedef struct {
    int64_t pts;
    unsigned width;
    int valid;
} VPFrameArea;
typedef struct {
    VPFrameArea entries[VP_AREA_SLOTS];
    unsigned next;
} VPFrameAreas;
static void vp_area_submit(VPFrameAreas *s, int64_t pts, unsigned width) {
    VPFrameArea *e = &s->entries[s->next++ % VP_AREA_SLOTS];
    e->pts = pts;
    e->width = width;
    e->valid = 1;
}
static unsigned vp_area_output(VPFrameAreas *s, int64_t pts) {
    for (unsigned i = 0; i < VP_AREA_SLOTS; ++i) {
        VPFrameArea *e = &s->entries[i];
        if (e->valid && e->pts == pts) {
            e->valid = 0;
            return e->width;
        }
    }
    return 0;
}
#endif
