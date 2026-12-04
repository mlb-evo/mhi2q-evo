#ifndef CR_NAV_SNAPSHOT_H
#define CR_NAV_SNAPSHOT_H
#include "maneuver.h"
#include "../common/carplay_nav.h"
#include <string.h>

typedef struct {
    uint64_t route_generation, maneuver_generation, distance_ms;
    int32_t distance_m;
    unsigned flags;
    struct cp_nav_fix fix;
    maneuver_state_t maneuver;
} cr_nav_snapshot_t;
typedef struct {
    cr_nav_snapshot_t current, pending;
    uint64_t owner_route, owner_maneuver;
    uint32_t token;
    unsigned parts, ready;
} cr_nav_decoder_t;
enum {
    CR_NAV_PART_BEGIN = 1,
    CR_NAV_PART_FIX = 2,
    CR_NAV_PART_GEOMETRY = 4,
    CR_NAV_PART_ALL = CR_NAV_PART_BEGIN | CR_NAV_PART_FIX | CR_NAV_PART_GEOMETRY
};
static inline uint32_t cr_nav_u32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline uint64_t cr_nav_u64(const uint8_t *p) {
    return ((uint64_t)cr_nav_u32(p) << 32) | cr_nav_u32(p + 4);
}
static inline int32_t cr_nav_i32(const uint8_t *p) {
    uint32_t u = cr_nav_u32(p);
    return u <= INT32_MAX ? (int32_t)u : -1 - (int32_t)(UINT32_MAX - u);
}
static inline int cr_nav_angle(const uint8_t *p) {
    unsigned n = ((unsigned)p[0] << 8) | p[1];
    return n <= INT16_MAX ? (int)n : (int)n - 65536;
}
static inline void cr_nav_clear(cr_nav_decoder_t *d) {
    memset(d, 0, sizeof(*d));
}
/* Every newly received MANEUVER revokes old evidence before its distance/owner
 * record arrives. Legacy/unowned maneuver packets therefore never admit a map. */
static inline void cr_nav_set_owner(cr_nav_decoder_t *d, const cr_cmd_t *progress) {
    if (!(progress->flags & CR_NAV_OWNER_FLAG) || !(progress->flags & CR_DISTANCE_FLAG)) {
        return;
    }
    d->owner_route = cr_nav_u64(progress->payload + CR_NAV_OWNER_ROUTE_OFFSET);
    d->owner_maneuver = cr_nav_u64(progress->payload + CR_NAV_OWNER_MANEUVER_OFFSET);
}
static inline int cr_nav_command(unsigned command) {
    return command == CMD_NAV_BEGIN || command == CMD_NAV_FIX || command == CMD_NAV_GEOMETRY ||
           command == CMD_NAV_COMMIT;
}
static inline int cr_nav_receive(cr_nav_decoder_t *d, const cr_cmd_t *cmd) {
    const uint8_t *p = cmd->payload;
    uint32_t token = cr_nav_u32(p + CR_NAV_TOKEN_OFFSET);
    if (!cr_nav_command(cmd->cmd)) {
        return 0;
    }
    if (cmd->cmd == CMD_NAV_BEGIN) {
        d->ready = d->parts = 0;
        memset(&d->current, 0, sizeof(d->current));
        memset(&d->pending, 0, sizeof(d->pending));
        d->token = token;
        if (!token || cmd->flags || (p[CR_NAV_FLAGS_OFFSET] & ~CR_NAV_FLAGS_ALL)) {
            return 0;
        }
        d->pending.route_generation = cr_nav_u64(p + CR_NAV_ROUTE_OFFSET);
        d->pending.maneuver_generation = cr_nav_u64(p + CR_NAV_MANEUVER_OFFSET);
        d->pending.distance_ms = cr_nav_u64(p + CR_NAV_DISTANCE_AT_OFFSET);
        d->pending.distance_m = cr_nav_i32(p + CR_NAV_DISTANCE_OFFSET);
        d->pending.flags = p[CR_NAV_FLAGS_OFFSET];
        d->parts = CR_NAV_PART_BEGIN;
        return 0;
    }
    if (!token || token != d->token || !d->parts || cmd->flags) {
        goto invalid;
    }
    if (cmd->cmd == CMD_NAV_FIX && d->parts == CR_NAV_PART_BEGIN) {
        struct cp_nav_fix *f = &d->pending.fix;
        f->source_epoch = cr_nav_u64(p + CR_NAV_FIX_EPOCH_OFFSET);
        f->observed_ms = cr_nav_u64(p + CR_NAV_FIX_AT_OFFSET);
        f->latitude_e7 = cr_nav_i32(p + CR_NAV_LAT_OFFSET);
        f->longitude_e7 = cr_nav_i32(p + CR_NAV_LON_OFFSET);
        f->course_mdeg = cr_nav_u32(p + CR_NAV_COURSE_OFFSET);
        f->speed_mm_s = cr_nav_u32(p + CR_NAV_SPEED_OFFSET);
        f->valid = p[CR_NAV_FIX_VALID_OFFSET];
        if (f->valid > 1 || f->latitude_e7 < -90 * CP_NAV_COORD_SCALE ||
            f->latitude_e7 > 90 * CP_NAV_COORD_SCALE ||
            f->longitude_e7 < -180 * CP_NAV_COORD_SCALE ||
            f->longitude_e7 > 180 * CP_NAV_COORD_SCALE ||
            f->course_mdeg >= 360 * CP_NAV_COURSE_SCALE) {
            goto invalid;
        }
        d->parts |= CR_NAV_PART_FIX;
        return 0;
    }
    if (cmd->cmd == CMD_NAV_GEOMETRY && d->parts == (CR_NAV_PART_BEGIN | CR_NAV_PART_FIX)) {
        maneuver_state_t *m = &d->pending.maneuver;
        m->icon = p[CR_NAV_ICON_OFFSET];
        m->exit_angle = (float)cr_nav_angle(p + CR_NAV_EXIT_OFFSET);
        m->junction_angle_count = p[CR_NAV_COUNT_OFFSET];
        if (m->icon >= ICON_COUNT || m->junction_angle_count > MAX_JUNCTION_ANGLES) {
            goto invalid;
        }
        for (int i = 0; i < m->junction_angle_count; ++i) {
            m->junction_angles[i] =
                (float)cr_nav_angle(p + CR_NAV_ANGLES_OFFSET + i * CR_NAV_ANGLE_BYTES);
        }
        d->parts |= CR_NAV_PART_GEOMETRY;
        return 0;
    }
    if (cmd->cmd == CMD_NAV_COMMIT && d->parts == CR_NAV_PART_ALL) {
        d->current = d->pending;
        d->parts = 0;
        d->ready = 1;
        return 1;
    }
invalid:
    d->ready = d->parts = 0;
    memset(&d->current, 0, sizeof(d->current));
    return 0;
}
static inline const cr_nav_snapshot_t *cr_nav_current(cr_nav_decoder_t *d, uint64_t now) {
    const cr_nav_snapshot_t *s = &d->current;
    if (!d->ready || !d->owner_route || !d->owner_maneuver ||
        s->route_generation != d->owner_route || s->maneuver_generation != d->owner_maneuver ||
        !(s->flags & CR_NAV_ACTIVE) || !s->fix.valid || !s->fix.source_epoch || !s->distance_ms ||
        s->distance_m < 0 || now < s->distance_ms || now < s->fix.observed_ms ||
        now - s->distance_ms > CP_NAV_FRESH_MS || now - s->fix.observed_ms > CP_NAV_FRESH_MS) {
        d->ready = 0;
        memset(&d->current, 0, sizeof(d->current));
        return NULL;
    }
    return s;
}
#endif
