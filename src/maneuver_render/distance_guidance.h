#ifndef CR_DISTANCE_GUIDANCE_H
#define CR_DISTANCE_GUIDANCE_H
#include "protocol.h"
#include "route_path.h"
#include <limits.h>
#include <math.h>
typedef struct {
    int32_t remaining_m, span_m;
} cr_distance_t;
static inline cr_distance_t cr_distance_unknown(void) {
    return (cr_distance_t){CR_DISTANCE_UNKNOWN, 0};
}
static inline int32_t cr_distance_read(const uint8_t *p) {
    uint32_t n = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    return n <= INT32_MAX ? (int32_t)n : CR_DISTANCE_UNKNOWN;
}
static inline cr_distance_t cr_distance_decode(const cr_cmd_t *cmd) {
    cr_distance_t d = cr_distance_unknown();
    if (cmd->cmd == CMD_PROGRESS && (cmd->flags & CR_DISTANCE_FLAG)) {
        d.remaining_m = cr_distance_read(cmd->payload + CR_PROGRESS_DISTANCE_OFFSET);
        d.span_m = cr_distance_read(cmd->payload + CR_PROGRESS_SPAN_OFFSET);
    }
    return d;
}
/* CarPlay adaptation: map the existing approach span onto the entry axis up to
 * the projection of the schematic junction origin. Not PSF map matching. */
static inline float cr_distance_cut(const route_path_t *path, cr_distance_t d, float head_length) {
    float dx, dy, length2, t, ratio, prefix, entry;
    const route_seg_t *s;
    if (!isfinite(head_length) || head_length <= 0 || d.remaining_m < 0 || d.span_m <= 0 ||
        d.remaining_m >= d.span_m || !path || path->seg_count < 2) {
        return 0;
    }
    /* maneuver.c prepends the animation extension as a separate line.
     * The following source segment is the incoming road. */
    s = path->segs;
    if (s[0].type != RSEG_LINE || s[1].type != RSEG_LINE) {
        return 0;
    }
    dx = s[0].x1 - s[0].x0;
    dy = s[0].y1 - s[0].y0;
    prefix = sqrtf(dx * dx + dy * dy);
    if (!isfinite(prefix)) {
        return 0;
    }
    ++s;
    dx = s->x1 - s->x0;
    dy = s->y1 - s->y0;
    length2 = dx * dx + dy * dy;
    if (!isfinite(length2) || length2 <= 0) {
        return 0;
    }
    t = ((path->junction_x - s->x0) * dx + (path->junction_y - s->y0) * dy) / length2;
    t = fmaxf(0, fminf(1, t));
    ratio = 1 - (float)d.remaining_m / (float)d.span_m;
    entry = sqrtf(length2);
    /* Preserve an original head-length of entry stroke, including straight
     * approach/arrival diagrams whose body ends before the junction anchor. */
    return (prefix + fminf(t * entry, fmaxf(0, entry - head_length))) * ratio;
}
typedef struct {
    cr_cmd_t maneuver;
    int waiting;
} cr_distance_snapshot_t;
/* A fragmented MANEUVER+PROGRESS pair never exposes half of its snapshot. */
static inline int cr_distance_snapshot_feed(cr_distance_snapshot_t *s, const cr_cmd_t *cmd,
                                            cr_cmd_t *complete) {
    if (cmd->cmd == CMD_CLEAR) {
        s->waiting = 0;
        return 0;
    }
    if (cmd->cmd == CMD_MANEUVER) {
        s->waiting = (cmd->flags & CR_DISTANCE_FLAG) != 0;
        s->maneuver = *cmd;
        if (!s->waiting) {
            *complete = *cmd;
            return 1;
        }
    } else if (cmd->cmd == CMD_PROGRESS && s->waiting) {
        s->waiting = 0;
        if (cmd->flags & CR_DISTANCE_FLAG) {
            *complete = s->maneuver;
            return 1;
        }
    }
    return 0;
}
#endif
