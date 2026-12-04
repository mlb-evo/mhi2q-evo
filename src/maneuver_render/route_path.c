/*
 * Route path -- segment-based path + 3D mesh extrusion.
 *
 * Builds a polyline from LINE/ARC segments, then extrudes it as a
 * single continuous stroked mesh with a top face, side walls, and
 * an arrowhead prism.
 *
 * Interior arc samples resolve to shared left/right offset points so the
 * top surface stays watertight across dense curves. Hard corners are
 * finished with rounded sectors on both sides of the joint, so turns and
 * roundabout entry/exit corners stay consistently rounded.
 *
 * 2D (x, y) -> 3D (x, height, z=y).
 *
 * Copyright (c) 2026 LuKa (@LuKa_dev)
 */

#include "../common/async_log.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "route_path.h"
#include "render.h"
#include "stock_route_geometry.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define ARC_STEP_DEG 3.0f /* densify arcs at ~3deg per point */

/* Height ramp:
 * - Tail fade: first 0.35 units sink to ground (within pre-extension, invisible).
 * - Entry to head: multiplicative ramp from 1x to 2x height.
 *   Anchored to ROUTE_EXTEND (maneuver entry) so the ramp is identical on
 *   standalone and combined paths — no visual jump at commit.
 * - Pre-extension (0.35..0.50): flat at 1x nominal height. */
#define HEIGHT_ENTRY_DIST                                                                          \
    RPATH_ANIMATION_EXTENSION /* maneuver entry = ROUTE_EXTEND from path start */
#define HEIGHT_RAMP_DIST                                                                           \
    0.25f /* reaches full overpass lift at the 0.04/unit slope before crossing */
/* Per-maneuver elevation lifts (world units added to base+top).
 * On combined paths, first/second can differ. Standalone: use first. */
static float g_ramp_lift_current = 0.0f;
static float g_ramp_lift_next = 0.0f;

void rpath_set_elevation(float first, float second) {
    g_ramp_lift_current = first;
    g_ramp_lift_next = second;
}

/* Ramp restart: distance on the combined path where the second maneuver
 * begins.  Each maneuver gets its own independent ramp from its own entry.
 * Set to -1 for standalone paths (single ramp). */
static float g_ramp_restart = -1.0f;

void rpath_set_ramp_restart(float d) {
    g_ramp_restart = d;
}

/* ================================================================
 * Path building
 * ================================================================ */

void rpath_clear(route_path_t *p) {
    p->seg_count = 0;
    p->pt_count = 0;
    p->total_length = 0.0f;
    p->junction_x = p->junction_y = 0.0f;
    p->arrow_x = 0.0f;
    p->arrow_y = 0.0f;
    p->arrow_angle = 0.0f;
    p->arrow_scale = 1;
    p->appended_arrow_scale = 0;
    p->appended_arrow_distance = 0;
    p->appended_arrow_segment = -1;
}

float rpath_arrow_scale_at(const route_path_t *p, float distance) {
    float scale = p->appended_arrow_scale > 0 && distance >= p->appended_arrow_distance
                      ? p->appended_arrow_scale
                      : p->arrow_scale;
    return scale == 0 ? 1 : scale;
}

void rpath_add_line(route_path_t *p, float x0, float y0, float x1, float y1) {
    if (p->seg_count >= RPATH_MAX_SEGS) {
        return;
    }
    route_seg_t *s = &p->segs[p->seg_count++];
    s->type = RSEG_LINE;
    s->x0 = x0;
    s->y0 = y0;
    s->x1 = x1;
    s->y1 = y1;
}

void rpath_add_arc(route_path_t *p, float cx, float cy, float radius, float start_rad,
                   float end_rad) {
    if (p->seg_count >= RPATH_MAX_SEGS) {
        return;
    }
    route_seg_t *s = &p->segs[p->seg_count++];
    s->type = RSEG_ARC;
    s->cx = cx;
    s->cy = cy;
    s->radius = radius;
    s->start_rad = start_rad;
    s->end_rad = end_rad;
}

void rpath_set_arrow(route_path_t *p, float x, float y, float angle_rad) {
    p->arrow_x = x;
    p->arrow_y = y;
    p->arrow_angle = angle_rad;
}

static void add_pt(route_path_t *p, float x, float y, int smooth) {
    if (p->pt_count >= RPATH_MAX_PTS) {
        return;
    }
    /* Skip duplicate points */
    if (p->pt_count > 0) {
        float dx = x - p->px[p->pt_count - 1];
        float dy = y - p->py[p->pt_count - 1];
        if (dx * dx + dy * dy < 1e-8f) {
            if (smooth) {
                p->pt_smooth[p->pt_count - 1] = 1;
            }
            return;
        }
    }
    p->px[p->pt_count] = x;
    p->py[p->pt_count] = y;
    p->pt_smooth[p->pt_count] = (unsigned char)(smooth ? 1 : 0);
    p->pt_count++;
}

void rpath_densify(route_path_t *p) {
    p->pt_count = 0;
    p->total_length = 0.0f;
    int i, appended_point = -1;

    for (i = 0; i < p->seg_count; i++) {
        route_seg_t *s = &p->segs[i];
        if (s->type == RSEG_LINE) {
            add_pt(p, s->x0, s->y0, 0);
            if (p->appended_arrow_scale > 0 && i == p->appended_arrow_segment) {
                appended_point = p->pt_count - 1;
            }
            add_pt(p, s->x1, s->y1, 0);
        } else {
            /* Arc -- emit points at ARC_STEP_DEG intervals */
            float sweep = s->end_rad - s->start_rad;
            float abs_sweep = fabsf(sweep);
            float step_rad = ARC_STEP_DEG * (float)M_PI / 180.0f;
            int steps = (int)(abs_sweep / step_rad) + 1;
            if (steps < 2) {
                steps = 2;
            }
            int j;
            for (j = 0; j <= steps; j++) {
                float t = (float)j / (float)steps;
                float angle = s->start_rad + sweep * t;
                float x = s->cx + s->radius * cosf(angle);
                float y = s->cy + s->radius * sinf(angle);
                add_pt(p, x, y, (j > 0 && j < steps));
                if (j == 0 && p->appended_arrow_scale > 0 && i == p->appended_arrow_segment) {
                    appended_point = p->pt_count - 1;
                }
            }
        }
    }

    /* Compute cumulative distance */
    p->dist[0] = 0.0f;
    for (i = 1; i < p->pt_count; i++) {
        float dx = p->px[i] - p->px[i - 1];
        float dy = p->py[i] - p->py[i - 1];
        p->dist[i] = p->dist[i - 1] + sqrtf(dx * dx + dy * dy);
    }
    if (p->pt_count > 0) {
        p->total_length = p->dist[p->pt_count - 1];
    }
    p->appended_arrow_distance = appended_point >= 0 ? p->dist[appended_point] : p->total_length;
}

/* Native KDK profile is the sole mesh builder. The route centerline and
 * animation window remain inputs; no legacy prism/join geometry is retained. */
void rpath_extrude_partial(const route_path_t *p, route_mesh_t *m, float width, float base,
                           float top, float t0, float t1, int cap_start, int cap_end, int tip) {
    (void)width;
    cr_stock_route_mesh(p, m, base, top, t0, t1, cap_start, cap_end, tip, g_ramp_lift_current,
                        g_ramp_lift_next, g_ramp_restart);
}
void rpath_extrude(const route_path_t *p, route_mesh_t *m, float width, float base, float top,
                   float t0, float t1) {
    rpath_extrude_partial(p, m, width, base, top, t0, t1, 1, 1, 1);
}

/* ================================================================
 * Transform + append -- for chaining maneuver route paths
 * ================================================================ */

void rpath_xform_append(route_path_t *dst, const route_path_t *src, float tx, float ty, float cos_r,
                        float sin_r, float rot_rad) {
    int i;
    if (src->seg_count && dst->seg_count < RPATH_MAX_SEGS) {
        dst->appended_arrow_segment = dst->seg_count;
        dst->appended_arrow_scale = rpath_arrow_scale_at(src, 0);
    }
    for (i = 0; i < src->seg_count; i++) {
        if (dst->seg_count >= RPATH_MAX_SEGS) {
            break;
        }
        const route_seg_t *s = &src->segs[i];
        route_seg_t *d = &dst->segs[dst->seg_count++];
        d->type = s->type;
        if (s->type == RSEG_LINE) {
            d->x0 = cos_r * s->x0 - sin_r * s->y0 + tx;
            d->y0 = sin_r * s->x0 + cos_r * s->y0 + ty;
            d->x1 = cos_r * s->x1 - sin_r * s->y1 + tx;
            d->y1 = sin_r * s->x1 + cos_r * s->y1 + ty;
        } else {
            d->cx = cos_r * s->cx - sin_r * s->cy + tx;
            d->cy = sin_r * s->cx + cos_r * s->cy + ty;
            d->radius = s->radius;
            d->start_rad = s->start_rad + rot_rad;
            d->end_rad = s->end_rad + rot_rad;
        }
    }
}

/* ================================================================
 * Debug overlay -- polyline + active window highlight
 * ================================================================ */

void rpath_draw_debug(const route_path_t *p, float t0, float t1) {
    if (p->pt_count < 2) {
        return;
    }

    float sd = t0 * p->total_length;
    float ed = t1 * p->total_length;
    float line_w = 0.003f;
    float dot_r = 0.006f;
    int i;

    for (i = 0; i < p->pt_count - 1; i++) {
        float mid_dist = (p->dist[i] + p->dist[i + 1]) * 0.5f;
        if (mid_dist >= sd && mid_dist <= ed) {
            /* Active window: yellow */
            render_thick_line(p->px[i], p->py[i], p->px[i + 1], p->py[i + 1], line_w, 1.0f, 1.0f,
                              0.0f, 0.8f);
        } else {
            /* Inactive: dark grey */
            render_thick_line(p->px[i], p->py[i], p->px[i + 1], p->py[i + 1], line_w, 0.3f, 0.3f,
                              0.3f, 0.5f);
        }
    }

    /* Red dots at vertices */
    for (i = 0; i < p->pt_count; i++) {
        render_disc(p->px[i], p->py[i], dot_r, 8, 1.0f, 0.0f, 0.0f, 0.8f);
    }
}

/* ================================================================
 * Drawing -- uses render.c vertex buffer + flush
 * ================================================================ */

void rpath_draw(const route_mesh_t *m, float r, float g, float b, float a) {
    if (!m->valid || m->vert_count == 0) {
        return;
    }

    render_set_material(RENDER_MAT_ROUTE_ACTIVE);
    /* Draw in batches that fit the render.c vertex buffer (MAX_VERTS=1200) */
    int drawn = 0;
    while (drawn < m->vert_count) {
        vb_reset();
        int batch = m->vert_count - drawn;
        if (batch > 1200) {
            batch = 1200;
        }
        batch = (batch / 3) * 3;
        if (batch == 0) {
            break;
        }

        int i;
        for (i = 0; i < batch; i++) {
            int idx = (drawn + i) * 6;
            vb_route_coverage_v(m->verts[idx], m->verts[idx + 1], m->verts[idx + 2],
                                m->verts[idx + 3], m->verts[idx + 4], m->verts[idx + 5],
                                m->coverage[drawn + i]);
        }
        vb_flush(r, g, b, a);
        drawn += batch;
    }
}
