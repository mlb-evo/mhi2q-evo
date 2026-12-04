/*
 * Maneuver icon rendering -- procedural GL icons for all CarPlay maneuver types.
 *
 * Single-FBO painter's algorithm:
 *   ROAD mask -- white outline drawn first, grey fill on top (same FBO)
 *   ROUTE -- real 3D extruded mesh (path-based, no mask)
 *
 * Outline and fill are rendered flat into the same FBO (no blending).
 * render_composite() applies materials and perspective (no subtraction).
 * Route is rendered as direct 3D geometry after composite.
 *
 * Copyright (c) 2026 LuKa (@LuKa_dev)
 */

#include <stdio.h>
#include <math.h>
#include <string.h>
#include "render.h"
#include "maneuver.h"
#include "../common/async_log.h"
#include "route_path.h"
#include "stock_route_geometry.h"
#include "stock_camera_animation.h"
#include "stock_animation_time.h"
#include "stock_original.h"
#include "visual_style.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ================================================================
 * Active route color (pavement colors come from original XML)
 * ================================================================ */

#define AC_R 0.353f /* #5AAAE6 */
#define AC_G 0.667f
#define AC_B 0.902f
#define AC_A 1.0f

/* ================================================================
 * Arrow dimensions (NDC)
 * ================================================================ */

/* Road thickness layers */
#define SHAFT_T CR_STYLE_ARROW_WIDTH
#define OL_W CR_STYLE_SHOULDER_WIDTH
#define SIDE_T CR_STYLE_ROAD_WIDTH
#define OL_T (SIDE_T + OL_W * 2)
#define HEAD_SZ cr_stock_route_head_length(SHAFT_T) /* arrowhead height */

/* Universal road lengths from junction center (y=0) */
#define ROAD_LEN 0.55f /* solid road length from junction (all directions) */
#define BLUE_LEN 0.50f /* blue active road length from junction */
#define FADE_LEN 0.30f /* fade distance beyond solid road */

/* Derived positions */
#define SHAFT_BOT (-ROAD_LEN) /* entry solid bottom */

/* Joint helpers */
#define JOINT_R cr_stock_route_min_radius()

/* Roundabout */
#define RAB_RING_R 0.29f /* roundabout ring radius */
#define RAB_BLUE_LEN                                                                               \
    0.46f /* roundabout active exit tip radius (fits SmallFrame across all 360 deg) */
#define RAB_ROAD_LEN 0.55f /* roundabout solid stub outer radius (full standard road length) */
#define RAB_FADE_LEN 0.28f /* roundabout radial stub fade length */

/* U-turn */
#define UTURN_GAP 0.18f      /* half-distance between entry/exit shafts */
#define UTURN_TOP 0.30f      /* top of U arc */
#define UTURN_ARROW (-0.10f) /* arrowhead Y on exit side */

/* Lane change / merge lateral offsets */
#define LANE_SHIFT 0.35f       /* lane change lateral offset */
#define MERGE_OFFSET 0.38f     /* merge ramp lateral offset */
#define BEND_LO (-0.15f)       /* lower S-bend point */
#define BEND_HI 0.15f          /* upper S-bend point */
#define MERGE_BEND_LO (-0.10f) /* merge lower S-bend point */

/* Arrived — concentric circle destination marker (matches stock HUD icon)
 *    ___
 *  (( . ))   outer = outline only (transparent inside)
 *    |X|     inner = filled (road end cap)
 *    |X|     road shaft
 */
#define ARRIVE_CENTER_Y 0.12f           /* shared center of both circles */
#define ARRIVE_ROAD_TOP ARRIVE_CENTER_Y /* road extends into inner circle center */
#define SNAP_SENTINEL 999.0f            /* large value for angle snap comparison */

/* Route extrusion heights */
#define ROUTE_BASE_Y cr_stock_route_base_y()
#define ROUTE_TOP_Y cr_stock_route_top_y()

/* Cached route mesh -- rebuilt only on maneuver state change */
static route_path_t g_route_path;
static route_mesh_t g_route_mesh;
static route_mesh_t g_route_tail_mesh;
static maneuver_scene_provider_t g_scene_provider;
static int g_cached_state_valid = 0;
static int g_cached_combined = 0;
static maneuver_state_t g_cached_s;
static maneuver_state_t g_cached_next;

void maneuver_set_scene_provider(const maneuver_scene_provider_t *provider) {
    if (provider && provider->build_route && provider->paint_masks) {
        g_scene_provider = *provider;
    } else {
        memset(&g_scene_provider, 0, sizeof(g_scene_provider));
    }
    g_cached_state_valid = 0;
    render_invalidate_masks();
}
static int scene_supplied(const maneuver_state_t *state) {
    return g_scene_provider.build_route &&
           (!g_scene_provider.handles || g_scene_provider.handles(g_scene_provider.context, state));
}
static void build_scene_route(const maneuver_state_t *state, route_path_t *path) {
    if (scene_supplied(state)) {
        g_scene_provider.build_route(g_scene_provider.context, state, path);
    } else {
        maneuver_build_route(state, path);
    }
}
static float route_base_y(void) {
    return g_scene_provider.build_route ? g_scene_provider.route_base_y : ROUTE_BASE_Y;
}
static float route_top_y(void) {
    return g_scene_provider.build_route ? g_scene_provider.route_top_y : ROUTE_TOP_Y;
}

static cr_distance_t g_distance_current = {CR_DISTANCE_UNKNOWN, 0},
                     g_distance_next = {CR_DISTANCE_UNKNOWN, 0};
void maneuver_set_distance(cr_distance_t current, cr_distance_t next) {
    if (memcmp(&current, &g_distance_current, sizeof(current)) ||
        memcmp(&next, &g_distance_next, sizeof(next))) {
        g_distance_current = current;
        g_distance_next = next;
        render_invalidate_masks();
    }
}

/* Route animation state -- sliding window */
static float g_route_slide =
    1.0f; /* slide parameter 0..2 (0=hidden, 1=in position, 2=pushed out) */
static uint32_t g_handoff_started_ms, g_handoff_duration_ms;
static int g_route_animating = 0;     /* 1 while any slide animation running */
static float g_anim_start = 0.0f;     /* slide value at animation start */
static float g_anim_target = 1.0f;    /* slide target (1.0 = arrive, 2.0 = push out) */
static float g_route_pre_frac = 0.0f; /* fraction of extended path before original start */
static float g_route_end_frac = 1.0f; /* fraction of extended path at original end */
static float g_t_tail = 0.0f;         /* computed tail fraction for extrusion */
static float g_t_head = 1.0f;         /* computed head fraction for extrusion */
static int g_route_debug = 0;         /* debug overlay toggle */
static float g_current_route_length =
    -1.0f;                        /* >0: unextended current route length in a combined path */
static int g_masks_only_mode = 0; /* append masks without composite/route draw */
static int g_combined_window_active = 0;
static float g_combined_start_tail_dist = 0.0f;
static float g_combined_start_head_dist = 0.0f;
static float g_combined_end_tail_dist = 0.0f;
static float g_combined_end_head_dist = 0.0f;
static float g_next_cam_pan_x = 0.0f;
static float g_next_cam_pan_y = 0.0f;
static float g_next_cam_rot = 0.0f;
static float g_xfade_mid_dist = 0.0f; /* midpoint between maneuver zones on combined path */
static cr_stock_camera_pose_t g_current_camera;
static cr_stock_camera_animation_t g_camera_animation;

static int g_camera_prepared_this_frame = 0;
#define ROUTE_EXTEND RPATH_ANIMATION_EXTENSION /* extension length beyond viewport */
#define ROUTE_TAIL_FADE_DIST                                                                       \
    0.35f /* only the pre-extension section that is normally off-screen                            \
           */
#define ROUTE_TAIL_FADE_SLICES 24
#define TRANSITION_PAD 0.15f /* minimum clear road between maneuver road zones */
#define XFADE_HALF 0.20f     /* spatial crossfade half-width in path distance */

static void clear_combined_transition(void) {
    if (g_combined_window_active || g_current_route_length > 0.0f) {
        g_cached_state_valid = 0;
    }
    g_current_route_length = -1.0f;
    g_combined_window_active = 0;
    g_combined_start_tail_dist = 0.0f;
    g_combined_start_head_dist = 0.0f;
    g_combined_end_tail_dist = 0.0f;
    g_combined_end_head_dist = 0.0f;
    g_next_cam_pan_x = 0.0f;
    g_next_cam_pan_y = 0.0f;
    g_next_cam_rot = 0.0f;
    g_xfade_mid_dist = 0.0f;
}

static void clear_camera_transition(void) {
    memset(&g_camera_animation, 0, sizeof(g_camera_animation));
}

/* Spatial crossfade: 0.0 = fully current maneuver, 1.0 = fully next maneuver.
 * Based on arrow head distance along combined path relative to the midpoint
 * between maneuver road zones. Smoothstepped over ±XFADE_HALF. */
static float spatial_xfade(void) {
    float total, head_dist, rel, pp;
    if (!g_combined_window_active || g_xfade_mid_dist <= 0.0f) {
        return 0.0f;
    }
    total = g_route_path.total_length;
    if (total < 1e-6f) {
        return 0.0f;
    }
    head_dist = g_t_head * total;
    rel = (head_dist - g_xfade_mid_dist) / XFADE_HALF;
    pp = (rel + 1.0f) * 0.5f;
    if (pp < 0.0f) {
        pp = 0.0f;
    }
    if (pp > 1.0f) {
        pp = 1.0f;
    }
    pp = pp * pp * (3.0f - 2.0f * pp); /* smoothstep */
    return pp;
}

int maneuver_is_animating(void) {
    /* The shared route/camera clock gates engine transitions. */
    return g_route_animating || g_camera_animation.active;
}

int maneuver_needs_redraw(void) {
    return g_route_animating || g_camera_animation.active;
}

int maneuver_is_presentationally_settled(void) {
    /* Original arrival art is static; only route/camera clocks drive redraw. */
    return !g_route_animating && !g_camera_animation.active;
}

void maneuver_set_slide(float t) {
    if (t < 0.0f) {
        t = 0.0f;
    }
    if (t > 2.0f) {
        t = 2.0f;
    }
    g_route_slide = t;
    g_route_animating = 0;
    clear_combined_transition();
    clear_camera_transition();
    g_camera_prepared_this_frame = 0;
}

float maneuver_get_slide(void) {
    return g_route_slide;
}

uint32_t maneuver_handoff_duration_ms(void) {
    uint32_t duration = 0;
    (void)cr_stock_animation_duration(cr_stock_original_kdk(), &duration);
    return duration;
}
void maneuver_start_push(void) {
    /* Seamless: keep current slide, just retarget to 2.0 */
    g_anim_start = g_route_slide;
    g_anim_target = 2.0f;
    g_route_animating = 1;
    clear_combined_transition();
    clear_camera_transition();
    g_camera_prepared_this_frame = 0;
    if (!cr_stock_animation_duration(cr_stock_original_kdk(), &g_handoff_duration_ms)) {
        g_route_animating = 0;
        render_geometry_failed();
        return;
    }
    g_handoff_started_ms = render_clock_ms();
}

int maneuver_is_pushing(void) {
    return g_route_animating && g_anim_target > 1.5f;
}

void maneuver_toggle_debug(void) {
    g_route_debug = !g_route_debug;
}

int maneuver_is_debug(void) {
    return g_route_debug;
}

/* Get start point and direction of a path segment */
static void seg_start_dir(const route_seg_t *s, float *x, float *y, float *dx, float *dy) {
    if (s->type == RSEG_LINE) {
        *x = s->x0;
        *y = s->y0;
        float ddx = s->x1 - s->x0, ddy = s->y1 - s->y0;
        float len = sqrtf(ddx * ddx + ddy * ddy);
        if (len < 1e-6f) {
            *dx = 0;
            *dy = 1;
        } else {
            *dx = ddx / len;
            *dy = ddy / len;
        }
    } else {
        *x = s->cx + s->radius * cosf(s->start_rad);
        *y = s->cy + s->radius * sinf(s->start_rad);
        float sign = (s->end_rad - s->start_rad >= 0) ? 1.0f : -1.0f;
        *dx = -sign * sinf(s->start_rad);
        *dy = sign * cosf(s->start_rad);
    }
}

/* Get end point and direction of a path segment */
static void seg_end_dir(const route_seg_t *s, float *x, float *y, float *dx, float *dy) {
    if (s->type == RSEG_LINE) {
        *x = s->x1;
        *y = s->y1;
        float ddx = s->x1 - s->x0, ddy = s->y1 - s->y0;
        float len = sqrtf(ddx * ddx + ddy * ddy);
        if (len < 1e-6f) {
            *dx = 0;
            *dy = 1;
        } else {
            *dx = ddx / len;
            *dy = ddy / len;
        }
    } else {
        *x = s->cx + s->radius * cosf(s->end_rad);
        *y = s->cy + s->radius * sinf(s->end_rad);
        float sign = (s->end_rad - s->start_rad >= 0) ? 1.0f : -1.0f;
        *dx = -sign * sinf(s->end_rad);
        *dy = sign * cosf(s->end_rad);
    }
}

/* Insert fillet arcs at segment junctions where tangent directions don't match.
 * Trims line segments linearly, arc segments by angular offset (stays on curve).
 * Must be called before rpath_extend/rpath_densify. */
static void rpath_fillet_junctions(route_path_t *p, float fillet_r) {
    if (p->seg_count < 2) {
        return;
    }

    route_seg_t new_segs[RPATH_MAX_SEGS];
    int new_count = 0;
    new_segs[new_count++] = p->segs[0];

    int i;
    for (i = 1; i < p->seg_count; i++) {
        if (new_count >= RPATH_MAX_SEGS - 2) {
            new_segs[new_count++] = p->segs[i];
            continue;
        }

        /* Junction: exit of prev, entry of next */
        float ex, ey, edx, edy;
        seg_end_dir(&new_segs[new_count - 1], &ex, &ey, &edx, &edy);
        float sx, sy, sdx, sdy;
        seg_start_dir(&p->segs[i], &sx, &sy, &sdx, &sdy);

        float dot = edx * sdx + edy * sdy;
        float alpha = acosf(dot < -1.0f ? -1.0f : (dot > 1.0f ? 1.0f : dot));

        if (alpha < 0.09f || alpha > (float)M_PI * 0.97f) {
            new_segs[new_count++] = p->segs[i];
            continue;
        }

        float vertex_half = ((float)M_PI - alpha) * 0.5f;
        float tan_vh = tanf(vertex_half);
        if (tan_vh < 1e-6f) {
            tan_vh = 1e-6f;
        }
        float t_dist = fillet_r / tan_vh;

        /* Segment arc-lengths for clamping */
        route_seg_t *prev = &new_segs[new_count - 1];
        route_seg_t *cur = &p->segs[i];
        float prev_len = (prev->type == RSEG_LINE)
                             ? sqrtf((prev->x1 - prev->x0) * (prev->x1 - prev->x0) +
                                     (prev->y1 - prev->y0) * (prev->y1 - prev->y0))
                             : fabsf(prev->end_rad - prev->start_rad) * prev->radius;
        float cur_len = (cur->type == RSEG_LINE)
                            ? sqrtf((cur->x1 - cur->x0) * (cur->x1 - cur->x0) +
                                    (cur->y1 - cur->y0) * (cur->y1 - cur->y0))
                            : fabsf(cur->end_rad - cur->start_rad) * cur->radius;
        float max_t = 0.45f * (prev_len < cur_len ? prev_len : cur_len);
        if (t_dist > max_t) {
            t_dist = max_t;
        }
        float actual_r = t_dist * tan_vh;
        float t_line_trim = t_dist;
        float da_arc_trim = 0.0f;

        /* Exact C1 tangent fillet for radial line meeting circle at 90 deg (roundabout):
         * Keep actual_r > JOINT_R (hw) so the inner stroke offset never pinches to zero. */
        if (prev->type != cur->type && fabsf(dot) < 0.05f) {
            const route_seg_t *orig_arc = (prev->type == RSEG_ARC) ? &p->segs[i - 1] : cur;
            float R = orig_arc->radius;
            float orig_sweep = fabsf(orig_arc->end_rad - orig_arc->start_rad);
            float line_len = (prev->type == RSEG_LINE) ? prev_len : cur_len;
            float da = fillet_r / R;
            if (da > 0.45f * orig_sweep) {
                da = 0.45f * orig_sweep;
            }
            float s_da = sinf(da);
            float rf = R * s_da / (1.0f - s_da);
            float tl = (R + rf) * cosf(da) - R;
            if (tl > 0.45f * line_len) {
                tl = 0.45f * line_len;
                rf = (tl * tl + 2.0f * R * tl) / (2.0f * R);
                da = asinf(rf / (R + rf));
            }
            actual_r = rf;
            t_line_trim = tl;
            da_arc_trim = da;
        }

        /* --- Trim prev segment, get T1 and tangent at T1 --- */
        float t1x, t1y, t1dx, t1dy;
        if (prev->type == RSEG_LINE) {
            t1x = prev->x1 - edx * t_line_trim;
            t1y = prev->y1 - edy * t_line_trim;
            t1dx = edx;
            t1dy = edy;
            prev->x1 = t1x;
            prev->y1 = t1y;
        } else {
            float sweep = prev->end_rad - prev->start_rad;
            float da = (da_arc_trim > 0.0f) ? da_arc_trim : (t_dist / prev->radius);
            /* Trim end: move end_rad back towards start */
            float new_end = (sweep > 0) ? prev->end_rad - da : prev->end_rad + da;
            prev->end_rad = new_end;
            t1x = prev->cx + prev->radius * cosf(new_end);
            t1y = prev->cy + prev->radius * sinf(new_end);
            float s = (sweep > 0) ? 1.0f : -1.0f;
            t1dx = -s * sinf(new_end);
            t1dy = s * cosf(new_end);
        }

        /* --- Trim next segment, get T2 and tangent at T2 --- */
        float t2x, t2y, t2dx, t2dy;
        route_seg_t trimmed = *cur;
        if (trimmed.type == RSEG_LINE) {
            t2x = trimmed.x0 + sdx * t_line_trim;
            t2y = trimmed.y0 + sdy * t_line_trim;
            t2dx = sdx;
            t2dy = sdy;
            trimmed.x0 = t2x;
            trimmed.y0 = t2y;
        } else {
            float sweep = trimmed.end_rad - trimmed.start_rad;
            float da = (da_arc_trim > 0.0f) ? da_arc_trim : (t_dist / trimmed.radius);
            /* Trim start: move start_rad forward towards end */
            float new_start = (sweep > 0) ? trimmed.start_rad + da : trimmed.start_rad - da;
            trimmed.start_rad = new_start;
            t2x = trimmed.cx + trimmed.radius * cosf(new_start);
            t2y = trimmed.cy + trimmed.radius * sinf(new_start);
            float s = (sweep > 0) ? 1.0f : -1.0f;
            t2dx = -s * sinf(new_start);
            t2dy = s * cosf(new_start);
        }

        /* --- Compute fillet arc from actual on-curve T1/T2 and tangents --- */
        float cross2 = t1dx * t2dy - t1dy * t2dx;

        /* Perpendicular to T1 tangent, towards inside of turn */
        float perp_x, perp_y;
        if (cross2 > 0) {
            perp_x = -t1dy;
            perp_y = t1dx;
        } else {
            perp_x = t1dy;
            perp_y = -t1dx;
        }

        /* Solve for radius so circle through T1 also passes through T2.
         * center = T1 + perp * r.  Need |center - T2| = r.
         * => r = -(dx²+dy²) / (2*(dx*perp_x + dy*perp_y))
         * where dx = t1x-t2x, dy = t1y-t2y */
        {
            float dx = t1x - t2x, dy = t1y - t2y;
            float d_perp = dx * perp_x + dy * perp_y;
            if (fabsf(d_perp) > 1e-6f) {
                actual_r = -(dx * dx + dy * dy) / (2.0f * d_perp);
                if (actual_r < 0.0f) {
                    perp_x = -perp_x;
                    perp_y = -perp_y;
                    actual_r = -actual_r;
                }
            }
        }
        float fcx = t1x + perp_x * actual_r;
        float fcy = t1y + perp_y * actual_r;

        float sa = atan2f(t1y - fcy, t1x - fcx);
        float ea = atan2f(t2y - fcy, t2x - fcx);

        if (cross2 > 0) {
            while (ea < sa) {
                ea += 2.0f * (float)M_PI;
            }
        } else {
            while (ea > sa) {
                ea -= 2.0f * (float)M_PI;
            }
        }

        /* Insert fillet arc segment */
        route_seg_t *f = &new_segs[new_count++];
        f->type = RSEG_ARC;
        f->cx = fcx;
        f->cy = fcy;
        f->radius = actual_r;
        f->start_rad = sa;
        f->end_rad = ea;
        f->x0 = f->x1 = 0;
        f->y0 = f->y1 = 0;

        new_segs[new_count++] = trimmed;
    }

    memcpy(p->segs, new_segs, new_count * sizeof(route_seg_t));
    p->seg_count = new_count;
}

/* Extend path with pre/post segments for sliding animation */
static void rpath_extend(route_path_t *p) {
    if (p->seg_count < 1 || p->seg_count + 2 > RPATH_MAX_SEGS) {
        return;
    }

    float sx, sy, sdx, sdy;
    seg_start_dir(&p->segs[0], &sx, &sy, &sdx, &sdy);

    float ex, ey, edx, edy;
    seg_end_dir(&p->segs[p->seg_count - 1], &ex, &ey, &edx, &edy);

    /* Shift segments up by 1 to make room for pre-segment */
    int i;
    for (i = p->seg_count - 1; i >= 0; i--) {
        p->segs[i + 1] = p->segs[i];
    }

    /* Pre-segment: extend backwards from first point */
    p->segs[0].type = RSEG_LINE;
    p->segs[0].x0 = sx - sdx * ROUTE_EXTEND;
    p->segs[0].y0 = sy - sdy * ROUTE_EXTEND;
    p->segs[0].x1 = sx;
    p->segs[0].y1 = sy;
    p->seg_count++;

    /* Post-segment: extend forward from last point */
    p->segs[p->seg_count].type = RSEG_LINE;
    p->segs[p->seg_count].x0 = ex;
    p->segs[p->seg_count].y0 = ey;
    p->segs[p->seg_count].x1 = ex + edx * ROUTE_EXTEND;
    p->segs[p->seg_count].y1 = ey + edy * ROUTE_EXTEND;
    p->seg_count++;
}

static float smooth01(float t) {
    if (t < 0.0f) {
        t = 0.0f;
    }
    if (t > 1.0f) {
        t = 1.0f;
    }
    return t * t * (3.0f - 2.0f * t);
}

static void apply_camera(const cr_stock_camera_pose_t *pose) {
    g_current_camera = *pose;
    render_set_camera_pose(pose);
    render_sync_camera();
}
static void set_default_camera(void) {
    cr_stock_camera_pose_t pose;
    if (!cr_stock_camera_from_presentation(cr_stock_original_kdk(), cr_stock_original_units(), 0, 0,
                                           0, &pose)) {
        render_geometry_failed();
        return;
    }
    apply_camera(&pose);
}

static void update_camera_transition(void) {
    cr_stock_camera_pose_t pose;
    if (!g_camera_animation.valid ||
        !cr_stock_camera_animation_sample(&g_camera_animation, render_clock_ms(), &pose)) {
        render_geometry_failed();
        return;
    }
    apply_camera(&pose);
}
static void update_combined_camera(void) {
    if (!g_camera_animation.valid) {
        cr_stock_camera_pose_t target;
        if (!cr_stock_camera_from_presentation(cr_stock_original_kdk(), cr_stock_original_units(),
                                               g_next_cam_pan_x, g_next_cam_pan_y, g_next_cam_rot,
                                               &target) ||
            !cr_stock_camera_animation_begin(cr_stock_original_kdk(), &g_current_camera, &target,
                                             g_handoff_started_ms, &g_camera_animation)) {
            render_geometry_failed();
            return;
        }
    }
    update_camera_transition();
}

/* Check if a maneuver needs elevation (path overlaps itself).
 * Returns lift in world units (0 = flat). Scaled to route thickness
 * (CR_STYLE_ROUTE_TOP_Y - CR_STYLE_ROUTE_BASE_Y = 0.006) so the upper pass
 * clears the lower pass while retaining the road-relative profile.
 * Roundabout: |exit_angle|>150 means exit stub near entry stub.
 * Turn: |exit_angle|>150 means near-U-turn. */
#define ELEV_LIFT 0.010f
float maneuver_builtin_elevation(const maneuver_state_t *s) {
    if (!s) {
        return 0.0f;
    }
    switch (s->icon) {
    case ICON_ROUNDABOUT: {
        float a = s->exit_angle;
        if (a < 0) {
            a = -a;
        }
        if (a > 150) {
            return ELEV_LIFT;
        }
        return 0.0f;
    }
    case ICON_TURN: {
        float a = s->exit_angle;
        if (a < 0) {
            a = -a;
        }
        if (a > 150) {
            return ELEV_LIFT;
        }
        return 0.0f;
    }
    default:
        return 0.0f;
    }
}

static float maneuver_elevation(const maneuver_state_t *s) {
    if (scene_supplied(s)) {
        return g_scene_provider.elevation ? g_scene_provider.elevation(g_scene_provider.context, s)
                                          : 0.0f;
    }
    return maneuver_builtin_elevation(s);
}

void maneuver_prepare_frame(const maneuver_state_t *s, const maneuver_state_t *next_state) {
    int combined = (next_state != NULL && maneuver_is_pushing());

    g_camera_prepared_this_frame = 0;

    if (s == NULL) {
        return;
    }

    if (!combined) {
        if (g_camera_animation.active) {
            update_camera_transition();
        } else {
            set_default_camera();
        }
        /* Standalone: no ramp restart */
        rpath_set_ramp_restart(-1.0f);
        {
            float e = maneuver_elevation(s);
            rpath_set_elevation(e, e);
        }
        g_camera_prepared_this_frame = 1;
    }
}

static void compute_slide_params(void) {
    if (g_route_path.total_length < 1e-6f) {
        g_route_pre_frac = 0.0f;
        g_route_end_frac = 1.0f;
        g_t_tail = 0.0f;
        g_t_head = (g_route_slide < 1.0f) ? g_route_slide : 1.0f;
        return;
    }
    g_route_pre_frac = ROUTE_EXTEND / g_route_path.total_length;
    g_route_end_frac = (g_route_path.total_length - ROUTE_EXTEND) / g_route_path.total_length;

    if (g_combined_window_active) {
        float range = g_anim_target - g_anim_start;
        float progress = (range > 0.01f) ? (g_route_slide - g_anim_start) / range : 1.0f;
        if (progress < 0.0f) {
            progress = 0.0f;
        }
        if (progress > 1.0f) {
            progress = 1.0f;
        }

        float tail_dist = g_combined_start_tail_dist +
                          (g_combined_end_tail_dist - g_combined_start_tail_dist) * progress;
        float head_dist = g_combined_start_head_dist +
                          (g_combined_end_head_dist - g_combined_start_head_dist) * progress;

        if (tail_dist < 0.0f) {
            tail_dist = 0.0f;
        }
        if (head_dist < 0.0f) {
            head_dist = 0.0f;
        }
        if (tail_dist > g_route_path.total_length) {
            tail_dist = g_route_path.total_length;
        }
        if (head_dist > g_route_path.total_length) {
            head_dist = g_route_path.total_length;
        }

        g_t_tail = tail_dist / g_route_path.total_length;
        g_t_head = head_dist / g_route_path.total_length;
        return;
    }

    /* slug_frac = fraction of path that the arrow covers.
     * For single maneuver: entire road = end_frac - pre_frac.
     * For combined path: one maneuver's worth (stored in g_current_route_length). */
    float slug_frac;
    if (g_current_route_length > 0.0f) {
        slug_frac = g_current_route_length / g_route_path.total_length;
    } else {
        slug_frac = g_route_end_frac - g_route_pre_frac;
    }

    g_t_head = g_route_pre_frac + g_route_slide * slug_frac;
    g_t_tail = g_route_slide >= 1
                   ? cr_distance_cut(&g_route_path, g_distance_current,
                                     HEAD_SZ * rpath_arrow_scale_at(&g_route_path, 0)) /
                         g_route_path.total_length
                   : 0;

    /* Clamp to valid range -- push-out moves head forward */
    if (g_t_head > 1.0f) {
        g_t_head = 1.0f;
    }
}

/* Extrude the full route into g_route_mesh. */
static void route_extrude_body(void) {
    rpath_extrude(&g_route_path, &g_route_mesh, SHAFT_T, route_base_y(), route_top_y(), g_t_tail,
                  g_t_head);
    if (g_t_head - g_t_tail > 1e-5f && !g_route_mesh.valid) {
        cp_log_printf("maneuver: body sweep failed points=%d length=%.9g window=%.9g..%.9g\n",
                      g_route_path.pt_count, (double)g_route_path.total_length, (double)g_t_tail,
                      (double)g_t_head);
        render_geometry_failed();
    }
}

/* Draw the route mesh. */
static void route_draw_window(float t0, float t1, float alpha, int cap_start, int cap_end,
                              int tip_end) {
    if (alpha <= 0.001f || t1 - t0 <= 1e-5f) {
        return;
    }

    rpath_extrude_partial(&g_route_path, &g_route_tail_mesh, SHAFT_T, route_base_y(), route_top_y(),
                          t0, t1, cap_start, cap_end, tip_end);
    if (!g_route_tail_mesh.valid) {
        cp_log_printf(
            "maneuver: window sweep failed points=%d length=%.9g window=%.9g..%.9g tip=%d\n",
            g_route_path.pt_count, (double)g_route_path.total_length, (double)t0, (double)t1,
            tip_end);
        render_geometry_failed();
    }
    rpath_draw(&g_route_tail_mesh, AC_R, AC_G, AC_B, AC_A * alpha);
}

static void route_draw_with_fade(void) {
    if (g_combined_window_active && g_route_path.total_length > 1e-6f) {
        float fade_t = g_t_tail + (ROUTE_TAIL_FADE_DIST / g_route_path.total_length);
        int i;

        if (fade_t > g_t_head) {
            fade_t = g_t_head;
        }

        if (fade_t > g_t_tail + 1e-5f) {
            for (i = 0; i < ROUTE_TAIL_FADE_SLICES; i++) {
                float u0 = (float)i / (float)ROUTE_TAIL_FADE_SLICES;
                float u1 = (float)(i + 1) / (float)ROUTE_TAIL_FADE_SLICES;
                float seg_t0 = g_t_tail + (fade_t - g_t_tail) * u0;
                float seg_t1 = g_t_tail + (fade_t - g_t_tail) * u1;
                int final_tail_slice =
                    (i == ROUTE_TAIL_FADE_SLICES - 1 && fade_t >= g_t_head - 1e-5f);

                route_draw_window(seg_t0, seg_t1, smooth01(u1), (i == 0), final_tail_slice,
                                  final_tail_slice);
            }
        }

        if (fade_t < g_t_head - 1e-5f) {
            route_draw_window(fade_t, g_t_head, 1.0f, 0, 1, 1);
        }
        return;
    }

    rpath_draw(&g_route_mesh, AC_R, AC_G, AC_B, AC_A);
}

/* Build a route path with arc fillets at interior vertices.
 * At each interior point where two segments meet, replace the sharp corner
 * with a circular arc tangent to both adjacent segments.
 * fillet_r = desired fillet radius (clamped to half min adjacent segment). */
static void build_filleted_path(route_path_t *p, const float *xs, const float *ys, int n,
                                float fillet_r) {
    int i;
    rpath_clear(p);
    if (n < 2) {
        return;
    }
    if (n == 2) {
        rpath_add_line(p, xs[0], ys[0], xs[1], ys[1]);
        return;
    }

    /* For each interior vertex i (1..n-2), compute fillet arcs. */
    /* We emit: line(prev_end -> T1), arc(T1 -> T2), then next segment starts at T2. */

    /* Track where the current segment starts (after previous fillet trimmed it) */
    float cur_sx = xs[0], cur_sy = ys[0];

    for (i = 1; i < n - 1; i++) {
        /* Incoming direction: from xs[i-1],ys[i-1] -> xs[i],ys[i] */
        float in_dx = xs[i] - xs[i - 1], in_dy = ys[i] - ys[i - 1];
        float in_len = sqrtf(in_dx * in_dx + in_dy * in_dy);
        /* Outgoing direction: from xs[i],ys[i] -> xs[i+1],ys[i+1] */
        float out_dx = xs[i + 1] - xs[i], out_dy = ys[i + 1] - ys[i];
        float out_len = sqrtf(out_dx * out_dx + out_dy * out_dy);

        if (in_len < 1e-6f || out_len < 1e-6f) {
            /* Degenerate segment -- just emit line to vertex */
            rpath_add_line(p, cur_sx, cur_sy, xs[i], ys[i]);
            cur_sx = xs[i];
            cur_sy = ys[i];
            continue;
        }

        /* Unit vectors */
        float in_ux = in_dx / in_len, in_uy = in_dy / in_len;
        float out_ux = out_dx / out_len, out_uy = out_dy / out_len;

        /* Cross product (determines turn direction) and dot product */
        float cross = in_ux * out_uy - in_uy * out_ux;
        float dot = in_ux * out_ux + in_uy * out_uy;

        /* Deflection angle (0 = straight, π = U-turn) */
        float alpha = acosf(dot < -1.0f ? -1.0f : (dot > 1.0f ? 1.0f : dot));

        /* Skip fillet for near-straight (<5deg) or near-reversal (>175deg) */
        if (alpha < 0.09f || alpha > (float)M_PI * 0.97f) {
            rpath_add_line(p, cur_sx, cur_sy, xs[i], ys[i]);
            cur_sx = xs[i];
            cur_sy = ys[i];
            continue;
        }

        /* Vertex half-angle = (π - alpha)/2.
         * Tangent distance from vertex to tangent point = R / tan(vertex_half). */
        float vertex_half = ((float)M_PI - alpha) * 0.5f;
        float tan_vh = tanf(vertex_half);
        if (tan_vh < 1e-6f) {
            tan_vh = 1e-6f;
        }
        float t_dist = fillet_r / tan_vh;

        /* Clamp to half of each adjacent segment's available length */
        float max_in = in_len * 0.45f;
        float max_out = out_len * 0.45f;
        float max_t = max_in < max_out ? max_in : max_out;
        if (t_dist > max_t) {
            t_dist = max_t;
        }
        float actual_r = t_dist * tan_vh;

        /* Tangent points */
        float t1x = xs[i] - in_ux * t_dist, t1y = ys[i] - in_uy * t_dist;
        float t2x = xs[i] + out_ux * t_dist, t2y = ys[i] + out_uy * t_dist;

        /* Arc center: perpendicular to incoming at T1, towards the turn */
        /* cross > 0 -> left turn, cross < 0 -> right turn */
        float perp_x, perp_y;
        if (cross > 0) {
            perp_x = -in_uy;
            perp_y = in_ux; /* left perpendicular */
        } else {
            perp_x = in_uy;
            perp_y = -in_ux; /* right perpendicular */
        }
        float cx = t1x + perp_x * actual_r;
        float cy = t1y + perp_y * actual_r;

        /* Arc angles (math convention: atan2) */
        float start_ang = atan2f(t1y - cy, t1x - cx);
        float end_ang = atan2f(t2y - cy, t2x - cx);

        /* Ensure correct winding: right turn = CW (decreasing angle),
         * left turn = CCW (increasing angle) */
        if (cross > 0) {
            /* Left turn -> CCW -> end > start */
            while (end_ang < start_ang) {
                end_ang += 2.0f * (float)M_PI;
            }
        } else {
            /* Right turn -> CW -> end < start */
            while (end_ang > start_ang) {
                end_ang -= 2.0f * (float)M_PI;
            }
        }

        /* Emit: line to T1, arc T1->T2 */
        rpath_add_line(p, cur_sx, cur_sy, t1x, t1y);
        rpath_add_arc(p, cx, cy, actual_r, start_ang, end_ang);

        /* Next segment starts at T2 */
        cur_sx = t2x;
        cur_sy = t2y;
    }

    /* Final segment: cur -> last point */
    rpath_add_line(p, cur_sx, cur_sy, xs[n - 1], ys[n - 1]);
}

/* ================================================================
 * Roundabout shared helpers
 * ================================================================ */

typedef struct {
    float snapped_deg; /* snapped exit angle in degrees */
    float exit_rad;    /* math radians: (90 - snapped_deg) * PI / 180 */
    int snapped_idx;   /* index into junction_angles, or -1 if no snap */
} rab_snap_t;

static rab_snap_t snap_roundabout_exit(float exit_angle_deg, const float *junction_angles,
                                       int junction_angle_count, int bap_geometry) {
    rab_snap_t r;
    r.snapped_deg = exit_angle_deg;
    r.snapped_idx = -1;
    if (!bap_geometry && junction_angle_count > 0) {
        int best = 0;
        float best_diff = SNAP_SENTINEL;
        int i;
        for (i = 0; i < junction_angle_count && i < MAX_JUNCTION_ANGLES; i++) {
            float diff = fabsf((float)junction_angles[i] - exit_angle_deg);
            if (diff > 180.0f) {
                diff = 360.0f - diff;
            }
            if (diff < best_diff) {
                best_diff = diff;
                best = i;
            }
        }
        if (best_diff < 30.0f) {
            r.snapped_deg = (float)junction_angles[best];
            r.snapped_idx = best;
        }
    }
    r.exit_rad = (90.0f - r.snapped_deg) * (float)M_PI / 180.0f;
    return r;
}

/* Compute arc start/end for roundabout traversal.
 * driving_side=0 → RHT (CCW), driving_side=1 → LHT (CW). */
static void roundabout_arc_range(float entry_rad, float exit_rad, int driving_side, float *arc_s,
                                 float *arc_e) {
    *arc_s = entry_rad;
    *arc_e = exit_rad;
    if (driving_side == 0) {
        while (*arc_e <= *arc_s) {
            *arc_e += 2.0f * (float)M_PI;
        }
        if (*arc_e - *arc_s < 0.01f) {
            *arc_e += 2.0f * (float)M_PI;
        }
    } else {
        while (*arc_e >= *arc_s) {
            *arc_e -= 2.0f * (float)M_PI;
        }
        if (*arc_s - *arc_e < 0.01f) {
            *arc_e -= 2.0f * (float)M_PI;
        }
    }
}

/* ================================================================
 * Route path building (standalone, no mask rendering)
 * ================================================================ */

typedef struct {
    float cx, cy, r, start, end, heading, x0, y0, tip_x, tip_y;
} roundabout_departure_t;

static roundabout_departure_t roundabout_departure(int driving_side) {
    roundabout_departure_t d;
    float sign = driving_side == 1 ? -1.0f : 1.0f;
    d.r = RAB_RING_R;
    d.cx = -sign * d.r;
    d.cy = -0.12f;
    d.start = driving_side == 1 ? (float)M_PI : 0.0f;
    d.end = driving_side == 1 ? (float)M_PI * 0.75f : (float)M_PI * 0.25f;
    d.heading = d.end;
    d.x0 = d.cx + d.r * cosf(d.end);
    d.y0 = d.cy + d.r * sinf(d.end);
    d.tip_x = d.x0 + 0.38f * cosf(d.heading);
    d.tip_y = d.y0 + 0.38f * sinf(d.heading);
    return d;
}

static void build_roundabout_departure(int side, route_path_t *path) {
    roundabout_departure_t d = roundabout_departure(side);
    rpath_clear(path);
    rpath_add_line(path, 0, SHAFT_BOT, 0, d.cy);
    rpath_add_arc(path, d.cx, d.cy, d.r, d.start, d.end);
    rpath_add_line(path, d.x0, d.y0, d.tip_x, d.tip_y);
    rpath_fillet_junctions(path, JOINT_R);
    rpath_set_arrow(path, d.tip_x, d.tip_y, d.heading);
}

/* Build route path for a single maneuver -- raw segments only.
 * No rpath_extend, no rpath_densify, no rpath_extrude.
 * Sets arrow position. Used by draw_* functions and for path chaining. */
void maneuver_build_route(const maneuver_state_t *state, route_path_t *path) {
    switch (state->icon) {
    case ICON_NONE:
        rpath_clear(path);
        break;
    case ICON_ROUNDABOUT_EXIT:
        build_roundabout_departure(state->driving_side, path);
        break;
    case ICON_APPROACH: {
        float straight_end = ARRIVE_ROAD_TOP - HEAD_SZ;
        rpath_clear(path);
        rpath_add_line(path, 0, SHAFT_BOT, 0, straight_end);
        rpath_set_arrow(path, 0, straight_end, (float)(M_PI * 0.5));
        break;
    }
    case ICON_TURN: {
        float angle_rad = (float)state->exit_angle * (float)M_PI / 180.0f;
        float end_x = BLUE_LEN * sinf(angle_rad);
        float end_y = BLUE_LEN * cosf(angle_rad);
        float pts_x[] = {0, 0, end_x};
        float pts_y[] = {SHAFT_BOT, 0, end_y};
        float radius = JOINT_R;
        float available = .45f * fminf(-SHAFT_BOT, BLUE_LEN);
        float deflection = fabsf(angle_rad);
        /* A near-return corner cannot fit a full-width sweep between the
         * original rays. Keep its XML-derived radius and translate the exit
         * axis instead of collapsing the radius or emitting a sharp reversal.
         * At the fit boundary this joins the ordinary tangent fillet exactly. */
        if (deflection > 0 &&
            (deflection >= (float)M_PI || radius * tanf(deflection * .5f) > available)) {
            float sign = angle_rad < 0 ? -1.0f : 1.0f;
            float arc_x = sign * radius * (1 - cosf(deflection));
            float arc_y = -available + radius * sinf(deflection);
            float start_angle = sign > 0 ? (float)M_PI : 0;
            end_x = arc_x + (BLUE_LEN - available) * sinf(angle_rad);
            end_y = arc_y + (BLUE_LEN - available) * cosf(angle_rad);
            rpath_clear(path);
            rpath_add_line(path, 0, SHAFT_BOT, 0, -available);
            rpath_add_arc(path, sign * radius, -available, radius, start_angle,
                          start_angle - angle_rad);
            rpath_add_line(path, arc_x, arc_y, end_x, end_y);
        } else {
            build_filleted_path(path, pts_x, pts_y, 3, radius);
        }
        float head_angle = (float)(M_PI * 0.5) - angle_rad;
        rpath_set_arrow(path, end_x, end_y, head_angle);
        break;
    }
    case ICON_UTURN: {
        int go_left = (state->driving_side == 0) ? 1 : 0;
        if (state->direction != 0) {
            go_left = (state->direction < 0) ? 1 : 0;
        }
        float enter_x = go_left ? UTURN_GAP : -UTURN_GAP;
        float exit_x = go_left ? -UTURN_GAP : UTURN_GAP;
        float top_y = UTURN_TOP;
        rpath_clear(path);
        rpath_add_line(path, enter_x, SHAFT_BOT, enter_x, top_y);
        if (go_left) {
            rpath_add_arc(path, 0, top_y, UTURN_GAP, 0, (float)M_PI);
        } else {
            rpath_add_arc(path, 0, top_y, UTURN_GAP, (float)M_PI, 0);
        }
        rpath_add_line(path, exit_x, top_y, exit_x, UTURN_ARROW);
        rpath_fillet_junctions(path, JOINT_R);
        rpath_set_arrow(path, exit_x, UTURN_ARROW, (float)(-M_PI * 0.5));
        break;
    }
    case ICON_ROUNDABOUT: {
        float ring_r = RAB_RING_R;
        float entry_rad = (float)(-M_PI * 0.5);
        rab_snap_t snap = snap_roundabout_exit((float)state->exit_angle, state->junction_angles,
                                               state->junction_angle_count, state->bap_geometry);
        float ext = RAB_BLUE_LEN - ring_r;
        float entry_pt_x = ring_r * cosf(entry_rad);
        float entry_pt_y = ring_r * sinf(entry_rad);
        float ex0_x = ring_r * cosf(snap.exit_rad);
        float ex0_y = ring_r * sinf(snap.exit_rad);
        float ex_tip_x = (ring_r + ext) * cosf(snap.exit_rad);
        float ex_tip_y = (ring_r + ext) * sinf(snap.exit_rad);
        float arc_s, arc_e;
        roundabout_arc_range(entry_rad, snap.exit_rad, state->driving_side, &arc_s, &arc_e);
        rpath_clear(path);
        rpath_add_line(path, 0, SHAFT_BOT, entry_pt_x, entry_pt_y);
        rpath_add_arc(path, 0, 0, ring_r, arc_s, arc_e);
        rpath_add_line(path, ex0_x, ex0_y, ex_tip_x, ex_tip_y);
        rpath_fillet_junctions(path, JOINT_R);
        rpath_set_arrow(path, ex_tip_x, ex_tip_y, snap.exit_rad);
        break;
    }
    case ICON_MERGE: {
        int go_right = (state->direction > 0) ? 1 : 0;
        float sign = go_right ? 1.0f : -1.0f;
        float start_x = sign * -MERGE_OFFSET;
        float pts_x[] = {start_x, start_x, 0, 0};
        float pts_y[] = {SHAFT_BOT, MERGE_BEND_LO, BEND_HI, BLUE_LEN};
        build_filleted_path(path, pts_x, pts_y, 4, JOINT_R);
        rpath_set_arrow(path, 0, BLUE_LEN, (float)(M_PI * 0.5));
        break;
    }
    case ICON_LANE_CHANGE:
    case ICON_EXIT: {
        float sign = (state->direction < 0) ? -1.0f : 1.0f;
        float shift = sign * LANE_SHIFT;
        float pts_x[] = {0, 0, shift, shift};
        float pts_y[] = {SHAFT_BOT, BEND_LO, BEND_HI, BLUE_LEN};
        build_filleted_path(path, pts_x, pts_y, 4, JOINT_R);
        rpath_set_arrow(path, shift, BLUE_LEN, (float)(M_PI * 0.5));
        break;
    }
    case ICON_ARRIVED:
    default: {
        rpath_clear(path);
        rpath_add_line(path, 0, SHAFT_BOT, 0, ARRIVE_CENTER_Y);
        rpath_set_arrow(path, 0, ARRIVE_CENTER_Y, (float)(M_PI * 0.5));
        break;
    }
    }
}

/* Get exit point and heading for a maneuver (for chaining). */
maneuver_exit_t maneuver_get_exit(const maneuver_state_t *state) {
    maneuver_exit_t ex = {0, 0, (float)(M_PI * 0.5)};
    switch (state->icon) {
    case ICON_ROUNDABOUT_EXIT: {
        roundabout_departure_t d = roundabout_departure(state->driving_side);
        ex.x = d.tip_x;
        ex.y = d.tip_y;
        ex.heading = d.heading;
        break;
    }
    case ICON_APPROACH: {
        ex.x = 0;
        ex.y = ARRIVE_ROAD_TOP - HEAD_SZ;
        ex.heading = (float)(M_PI * 0.5);
        break;
    }
    case ICON_TURN: {
        route_path_t path;
        maneuver_build_route(state, &path);
        ex.x = path.arrow_x;
        ex.y = path.arrow_y;
        ex.heading = path.arrow_angle;
        break;
    }
    case ICON_UTURN: {
        int go_left = (state->driving_side == 0) ? 1 : 0;
        if (state->direction != 0) {
            go_left = (state->direction < 0) ? 1 : 0;
        }
        ex.x = go_left ? -UTURN_GAP : UTURN_GAP;
        ex.y = UTURN_ARROW;
        ex.heading = (float)(-M_PI * 0.5);
        break;
    }
    case ICON_ROUNDABOUT: {
        float ring_r = RAB_RING_R;
        rab_snap_t snap = snap_roundabout_exit((float)state->exit_angle, state->junction_angles,
                                               state->junction_angle_count, state->bap_geometry);
        float ext = RAB_BLUE_LEN - ring_r;
        ex.x = (ring_r + ext) * cosf(snap.exit_rad);
        ex.y = (ring_r + ext) * sinf(snap.exit_rad);
        ex.heading = snap.exit_rad;
        break;
    }
    case ICON_MERGE:
        ex.x = 0;
        ex.y = BLUE_LEN;
        ex.heading = (float)(M_PI * 0.5);
        break;
    case ICON_LANE_CHANGE:
    case ICON_EXIT: {
        float sign = (state->direction < 0) ? -1.0f : 1.0f;
        ex.x = sign * LANE_SHIFT;
        ex.y = BLUE_LEN;
        ex.heading = (float)(M_PI * 0.5);
        break;
    }
    default: /* ARRIVED -- terminal, no meaningful exit */
        ex.x = 0;
        ex.y = ARRIVE_CENTER_Y;
        ex.heading = (float)(M_PI * 0.5);
        break;
    }
    return ex;
}

static maneuver_exit_t route_path_get_start_pose(const route_path_t *path) {
    maneuver_exit_t st = {0, SHAFT_BOT, (float)(M_PI * 0.5)};
    if (path->seg_count > 0) {
        float sx, sy, sdx, sdy;
        seg_start_dir(&path->segs[0], &sx, &sy, &sdx, &sdy);
        st.x = sx;
        st.y = sy;
        st.heading = atan2f(sdy, sdx);
    }
    return st;
}

static maneuver_exit_t route_path_get_end_pose(const route_path_t *path) {
    maneuver_exit_t ex = {0, ARRIVE_ROAD_TOP - HEAD_SZ, (float)(M_PI * 0.5)};
    if (path->seg_count > 0) {
        float exx, exy, edx, edy;
        seg_end_dir(&path->segs[path->seg_count - 1], &exx, &exy, &edx, &edy);
        ex.x = exx;
        ex.y = exy;
        ex.heading = atan2f(edy, edx);
    }
    return ex;
}

static float maneuver_exit_road_reach(const maneuver_state_t *state);
static float maneuver_entry_road_reach(const maneuver_state_t *state);
static void compute_combined_transform_from_poses(maneuver_exit_t cur_end, maneuver_exit_t cur_exit,
                                                  float cur_exit_reach, maneuver_exit_t next_start,
                                                  float next_entry_reach, float *out_tx,
                                                  float *out_ty, float *out_cos_r, float *out_sin_r,
                                                  float *out_rot);

static void bounds_include_pt(float x, float y, float *max_abs_x, float *max_abs_y) {
    float ax = fabsf(x);
    float ay = fabsf(y);

    if (ax > *max_abs_x) {
        *max_abs_x = ax;
    }
    if (ay > *max_abs_y) {
        *max_abs_y = ay;
    }
}

static void bounds_include_box(float tx, float ty, float cos_r, float sin_r, float half_w,
                               float half_h, float *max_abs_x, float *max_abs_y) {
    static const float k_corners[4][2] = {
        {-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
    int i;

    for (i = 0; i < 4; i++) {
        float lx = k_corners[i][0] * half_w;
        float ly = k_corners[i][1] * half_h;
        float x = cos_r * lx - sin_r * ly + tx;
        float y = sin_r * lx + cos_r * ly + ty;
        bounds_include_pt(x, y, max_abs_x, max_abs_y);
    }
}

void maneuver_get_transition_mask_bounds(float *out_abs_x, float *out_abs_y) {
    static int s_bounds_cached = 0;
    static float s_cached_abs_x = 0.0f;
    static float s_cached_abs_y = 0.0f;

    if (s_bounds_cached) {
        if (out_abs_x != NULL) {
            *out_abs_x = s_cached_abs_x;
        }
        if (out_abs_y != NULL) {
            *out_abs_y = s_cached_abs_y;
        }
        return;
    }

    /* This conservative allocation envelope is computed from built-in sample
     * states, not the provider's current/next snapshot identities. A viewport
     * resize must never ask a provider to resolve these synthetic states. */
    maneuver_scene_provider_t saved_provider = g_scene_provider;
    memset(&g_scene_provider, 0, sizeof(g_scene_provider));
    const float local_half_w = ROAD_LEN + FADE_LEN + OL_T * 0.5f;
    const float local_half_h = ROAD_LEN + FADE_LEN + OL_T * 0.5f;
    const float safety = 1.05f;
    static const maneuver_state_t samples[] = {
        {.icon = ICON_APPROACH},
        {.icon = ICON_TURN, .exit_angle = 30},
        {.icon = ICON_TURN, .exit_angle = 90},
        {.icon = ICON_TURN, .exit_angle = 135},
        {.icon = ICON_TURN, .exit_angle = -30},
        {.icon = ICON_TURN, .exit_angle = -90},
        {.icon = ICON_TURN, .exit_angle = -135},
        {.icon = ICON_UTURN, .driving_side = 0},
        {.icon = ICON_UTURN, .driving_side = 1},
        {.icon = ICON_MERGE, .direction = -1},
        {.icon = ICON_MERGE, .direction = 1},
        {.icon = ICON_EXIT, .direction = -1},
        {.icon = ICON_EXIT, .direction = 1},
        {.icon = ICON_ROUNDABOUT, .exit_angle = 90, .driving_side = 0},
        {.icon = ICON_ROUNDABOUT, .exit_angle = 0, .driving_side = 0},
        {.icon = ICON_ROUNDABOUT, .exit_angle = -90, .driving_side = 0},
        {.icon = ICON_ROUNDABOUT, .exit_angle = 180, .driving_side = 0},
        {.icon = ICON_ROUNDABOUT, .exit_angle = 90, .driving_side = 1},
        {.icon = ICON_ROUNDABOUT, .exit_angle = 0, .driving_side = 1},
        {.icon = ICON_ROUNDABOUT, .exit_angle = -90, .driving_side = 1},
        {.icon = ICON_ROUNDABOUT, .exit_angle = 180, .driving_side = 1},
        {.icon = ICON_LANE_CHANGE, .direction = -1},
        {.icon = ICON_LANE_CHANGE, .direction = 1},
        {.icon = ICON_ROUNDABOUT_EXIT, .driving_side = 0},
        {.icon = ICON_ROUNDABOUT_EXIT, .driving_side = 1},
        {.icon = ICON_ARRIVED},
    };
    enum { SAMPLE_COUNT = (int)(sizeof(samples) / sizeof(samples[0])) };
    maneuver_exit_t start_poses[SAMPLE_COUNT];
    maneuver_exit_t end_poses[SAMPLE_COUNT];
    maneuver_exit_t exit_poses[SAMPLE_COUNT];
    float exit_reaches[SAMPLE_COUNT];
    float entry_reaches[SAMPLE_COUNT];
    float max_abs_x = local_half_w;
    float max_abs_y = local_half_h;
    int i, j;

    /* Precompute each sample's extended route poses once (26 builds instead of 2028). */
    for (i = 0; i < SAMPLE_COUNT; i++) {
        route_path_t path;
        build_scene_route(&samples[i], &path);
        rpath_extend(&path);
        start_poses[i] = route_path_get_start_pose(&path);
        end_poses[i] = route_path_get_end_pose(&path);
        exit_poses[i] = maneuver_get_exit(&samples[i]);
        exit_reaches[i] = maneuver_exit_road_reach(&samples[i]);
        entry_reaches[i] = maneuver_entry_road_reach(&samples[i]);
    }

    bounds_include_box(0.0f, 0.0f, 1.0f, 0.0f, local_half_w, local_half_h, &max_abs_x, &max_abs_y);

    for (i = 0; i < SAMPLE_COUNT; i++) {
        for (j = 0; j < SAMPLE_COUNT; j++) {
            float tx, ty, cos_r, sin_r, rot;

            compute_combined_transform_from_poses(end_poses[i], exit_poses[i], exit_reaches[i],
                                                  start_poses[j], entry_reaches[j], &tx, &ty,
                                                  &cos_r, &sin_r, &rot);
            bounds_include_box(tx, ty, cos_r, sin_r, local_half_w, local_half_h, &max_abs_x,
                               &max_abs_y);
        }
    }

    s_cached_abs_x = max_abs_x * safety;
    s_cached_abs_y = max_abs_y * safety;
    s_bounds_cached = 1;
    if (out_abs_x != NULL) {
        *out_abs_x = s_cached_abs_x;
    }
    if (out_abs_y != NULL) {
        *out_abs_y = s_cached_abs_y;
    }
    g_scene_provider = saved_provider;
}

/* Road reach past exit/before entry along the connecting heading.
 * Exit: how far road mask extends past maneuver_get_exit() point.
 * Entry: how far road mask extends below SHAFT_BOT. */
static float maneuver_exit_road_reach(const maneuver_state_t *state) {
    if (scene_supplied(state)) {
        return g_scene_provider.road_reach
                   ? g_scene_provider.road_reach(g_scene_provider.context, state, 0)
                   : 0;
    }
    if (state != NULL && state->icon == ICON_ROUNDABOUT) {
        return (RAB_ROAD_LEN - RAB_BLUE_LEN) + RAB_FADE_LEN;
    }
    return (ROAD_LEN - BLUE_LEN) + FADE_LEN; /* 0.05 + 0.30 = 0.35 */
}

static float maneuver_entry_road_reach(const maneuver_state_t *state) {
    (void)state;
    if (scene_supplied(state)) {
        return g_scene_provider.road_reach
                   ? g_scene_provider.road_reach(g_scene_provider.context, state, 1)
                   : 0;
    }
    return FADE_LEN; /* 0.30 */
}

static void compute_combined_transform_from_poses(maneuver_exit_t cur_end, maneuver_exit_t cur_exit,
                                                  float cur_exit_reach, maneuver_exit_t next_start,
                                                  float next_entry_reach, float *out_tx,
                                                  float *out_ty, float *out_cos_r, float *out_sin_r,
                                                  float *out_rot) {
    float rot = cur_end.heading - next_start.heading;
    float cos_r = cosf(rot);
    float sin_r = sinf(rot);
    float ns_rx = cos_r * next_start.x - sin_r * next_start.y;
    float ns_ry = sin_r * next_start.x + cos_r * next_start.y;
    float tx = cur_end.x - ns_rx;
    float ty = cur_end.y - ns_ry;

    /* Part A: enforce minimum separation between junction centers.
     * Project center-to-center onto exit heading; if too small, push out. */
    {
        float hdx = cosf(cur_exit.heading);
        float hdy = sinf(cur_exit.heading);
        float proj = tx * hdx + ty * hdy;
        float min_sep = cur_exit_reach + next_entry_reach + TRANSITION_PAD;
        if (proj < min_sep) {
            float deficit = min_sep - proj;
            tx += deficit * hdx;
            ty += deficit * hdy;
        }
    }

    *out_tx = tx;
    *out_ty = ty;
    *out_cos_r = cos_r;
    *out_sin_r = sin_r;
    *out_rot = rot;
}

/* ================================================================
 * Icon drawing functions -- 3 mask passes each
 * ================================================================ */

/* ================================================================
 * Main dispatch
 * ================================================================ */

static void draw_supplied_scene(const maneuver_state_t *s, float tx, float ty, float cos_r,
                                float sin_r) {
    /* Providers may use the camera for local layout calculations. Restore the
     * engine's pose before compositing; road masks never steer the handoff. */
    cr_stock_camera_pose_t camera = g_current_camera;
    if (!scene_supplied(s)) {
        render_begin_outline_mask();
        render_end_outline_mask();
        render_geometry_failed();
        return;
    }
    g_scene_provider.paint_masks(g_scene_provider.context, s, tx, ty, cos_r, sin_r);
    apply_camera(&camera);
    if (g_masks_only_mode) {
        return;
    }
    build_scene_route(s, &g_route_path);
    rpath_extend(&g_route_path);
    rpath_densify(&g_route_path);
    compute_slide_params();
    route_extrude_body();
    render_composite();
    route_draw_with_fade();
}

/* A bitmap arrival has no 3D terminal mesh. Mixed transitions retain the
 * project's common handoff clock, blending whole scenes in native pixel size.
 * They do not claim the stock controller's full mode-switch lifecycle. */
static void draw_arrival_layer(const maneuver_state_t *s, float alpha, cr_distance_t distance) {
    if (alpha <= 0) {
        return;
    }
    render_set_global_alpha(alpha);
    if (s->icon == ICON_ARRIVED) {
        render_sprite_arrival(s->direction);
    } else {
        float slide = g_route_slide;
        cr_distance_t previous_distance = g_distance_current;
        g_distance_current = distance;
        g_route_slide = 1;
        render_select_road_fbo(0);
        draw_supplied_scene(s, 0, 0, 1, 0);
        g_route_slide = slide;
        g_distance_current = previous_distance;
    }
}
static void draw_arrival_transition(const maneuver_state_t *s, const maneuver_state_t *next,
                                    int combined) {
    float alpha = render_get_global_alpha(), t = 0;
    set_default_camera();
    if (combined) {
        float range = g_anim_target - g_anim_start;
        t = range > 0 ? (g_route_slide - g_anim_start) / range : 1;
        t = fmaxf(0, fminf(1, t));
    }
    draw_arrival_layer(s, alpha * (1 - t), g_distance_current);
    if (combined) {
        draw_arrival_layer(next, alpha * t, g_distance_next);
    }
    render_set_global_alpha(alpha);
}

void maneuver_tick_animation(void) {
    if (g_route_animating) {
        float progress = cr_stock_animation_fraction(
            cr_stock_animation_elapsed(g_handoff_started_ms, render_clock_ms()),
            g_handoff_duration_ms);
        /* Our forward-only handoff holds its start on a backward clock sample. */
        if (progress < 0) {
            progress = 0;
        }
        g_route_slide = g_anim_start + (g_anim_target - g_anim_start) * progress;
        if (progress >= 1) {
            g_route_slide = g_anim_target;
            g_route_animating = 0;
        }
    }
}
float maneuver_handoff_fraction(void) {
    float range = g_anim_target - g_anim_start;
    return range > 0 ? fmaxf(0, fminf(1, (g_route_slide - g_anim_start) / range)) : 1;
}
void maneuver_draw_settled(const maneuver_state_t *s, cr_distance_t distance, float alpha) {
    float old_alpha = render_get_global_alpha();
    set_default_camera();
    draw_arrival_layer(s, alpha, distance);
    render_set_global_alpha(old_alpha);
}

void maneuver_draw(const maneuver_state_t *s, const maneuver_state_t *next_state) {
    if (s->icon == ICON_NONE && next_state == NULL) {
        g_cached_state_valid = 0;
        render_select_road_fbo(0);
        render_begin_outline_mask();
        render_end_outline_mask();
        render_composite();
        return;
    }
    /* Combined path: when pushing with a known next maneuver, build joined route
     * after the draw_* pass so arrow slides continuously between maneuvers. */
    int combined = (next_state != NULL && maneuver_is_pushing());
    if (!combined) {
        g_combined_window_active = 0;
    }

    if (!g_cached_state_valid || g_cached_combined != combined ||
        memcmp(&g_cached_s, s, sizeof(*s)) != 0 ||
        (combined && memcmp(&g_cached_next, next_state, sizeof(*next_state)) != 0)) {
        render_invalidate_masks();
        g_cached_state_valid = 1;
        g_cached_combined = combined;
        g_cached_s = *s;
        if (combined) {
            g_cached_next = *next_state;
        }
    }

    if (!combined) {
        if (!g_camera_prepared_this_frame) {
            if (g_camera_animation.active) {
                update_camera_transition();
            } else {
                set_default_camera();
            }
        }
    }
    g_camera_prepared_this_frame = 0;

    /* The schematic arrow window and recovered camera share one start and
     * XML duration. No accumulated frame-speed or curvature-dependent clock. */
    float previous_route_slide = g_route_slide;
    maneuver_tick_animation();

    if (s->icon == ICON_ARRIVED || (combined && next_state->icon == ICON_ARRIVED)) {
        draw_arrival_transition(s, next_state, combined);
        return;
    }

    /* If masks are cached and still valid, just re-composite + rebuild mesh at current slide
     * (handles perspective animation and route animation without re-rendering masks) */
    if (!render_masks_dirty()) {
        compute_slide_params();
        if (combined) {
            rpath_set_ramp_restart(g_current_route_length + 2.0f * ROUTE_EXTEND);
            rpath_set_elevation(maneuver_elevation(s), maneuver_elevation(next_state));
            update_combined_camera();
        }
        if (!g_combined_window_active &&
            (g_route_animating || g_route_slide != 1.0f || g_route_slide != previous_route_slide)) {
            /* Rebuild mesh at current slide (path segments still cached in g_route_path) */
            route_extrude_body();
        }
        /* Composite with road fade during push (spatial crossfade using cached FBO 0 and FBO 1) */
        if (combined) {
            float pp = spatial_xfade();
            float base_alpha = render_get_global_alpha();
            render_select_road_fbo(0);
            render_set_global_alpha(base_alpha * (1.0f - pp));
            render_composite();
            render_reset_depth();
            render_select_road_fbo(1);
            render_set_global_alpha(base_alpha * pp);
            render_composite();
            render_select_road_fbo(0);
            render_set_global_alpha(base_alpha);
        } else {
            render_select_road_fbo(0);
            render_composite();
        }
        route_draw_with_fade();
        if (g_route_debug) {
            rpath_draw_debug(&g_route_path, g_t_tail, g_t_head);
        }
        return;
    }

/* Dispatch mask + route rendering for a state */
#define DISPATCH_DRAW(st) draw_supplied_scene((st), 0, 0, 1, 0)

    /* Render current maneuver masks into FBO 0 (+ composite if not combined) */
    render_select_road_fbo(0);
    if (combined) {
        g_masks_only_mode = 1;
        DISPATCH_DRAW(s);
        g_masks_only_mode = 0;
    } else {
        DISPATCH_DRAW(s);
    }

    /* When combined, rebuild joined route path and draw it */
    if (combined) {
        /* Rebuild combined path (draw_* overwrote g_route_path).
         * Each maneuver keeps its own pre/post extension so the handoff has
         * spacing, and the FBO uses the same transform. */
        route_path_t next_path;
        float rot, cos_r, sin_r;
        float tx, ty;
        build_scene_route(s, &g_route_path);

        /* Keep the unextended road length for route layout and elevation. */
        rpath_densify(&g_route_path);
        g_current_route_length = g_route_path.total_length;
        rpath_extend(&g_route_path);

        build_scene_route(next_state, &next_path);
        rpath_densify(&next_path);
        float next_road_len = next_path.total_length;
        rpath_extend(&next_path);
        {
            maneuver_exit_t cur_end = route_path_get_end_pose(&g_route_path);
            maneuver_exit_t cur_exit = scene_supplied(s) ? cur_end : maneuver_get_exit(s);
            compute_combined_transform_from_poses(cur_end, cur_exit, maneuver_exit_road_reach(s),
                                                  route_path_get_start_pose(&next_path),
                                                  maneuver_entry_road_reach(next_state), &tx, &ty,
                                                  &cos_r, &sin_r, &rot);
        }

        /* Set ramp restart at boundary where next maneuver's path begins.
         * Current extended path length = slug + 2*ROUTE_EXTEND.
         * Elevation = max of current and next (either may self-overlap). */
        rpath_set_ramp_restart(g_current_route_length + 2.0f * ROUTE_EXTEND);
        rpath_set_elevation(maneuver_elevation(s), maneuver_elevation(next_state));
        rpath_xform_append(&g_route_path, &next_path, tx, ty, cos_r, sin_r, rot);
        float ax = cos_r * next_path.arrow_x - sin_r * next_path.arrow_y + tx;
        float ay = sin_r * next_path.arrow_x + cos_r * next_path.arrow_y + ty;
        rpath_set_arrow(&g_route_path, ax, ay, next_path.arrow_angle + rot);
        rpath_densify(&g_route_path);

        /* Part B: spatial crossfade midpoint -- halfway between road zones */
        {
            float cur_zone_end =
                ROUTE_EXTEND + g_current_route_length + maneuver_exit_road_reach(s);
            float next_zone_start = g_route_path.total_length - ROUTE_EXTEND - next_road_len -
                                    maneuver_entry_road_reach(next_state);
            if (next_zone_start < cur_zone_end) {
                next_zone_start = cur_zone_end;
            }
            g_xfade_mid_dist = 0.5f * (cur_zone_end + next_zone_start);
        }

        /* Morph the visible blue body from the current maneuver window to the
         * committed next-maneuver window so the handoff lands on the exact
         * standalone next-state pose. */
        {
            float current_total = g_current_route_length + 2.0f * ROUTE_EXTEND;
            float start_head = ROUTE_EXTEND + g_anim_start * g_current_route_length;
            float start_tail = cr_distance_cut(&g_route_path, g_distance_current,
                                               HEAD_SZ * rpath_arrow_scale_at(&g_route_path, 0));
            float end_head = g_route_path.total_length - ROUTE_EXTEND;
            float end_tail = g_route_path.total_length - (next_road_len + 2 * ROUTE_EXTEND) +
                             cr_distance_cut(&next_path, g_distance_next,
                                             HEAD_SZ * rpath_arrow_scale_at(&next_path, 0));

            if (start_head < 0.0f) {
                start_head = 0.0f;
            }
            if (start_head > current_total) {
                start_head = current_total;
            }
            if (start_tail < 0.0f) {
                start_tail = 0.0f;
            }
            if (start_tail > current_total) {
                start_tail = current_total;
            }
            if (end_tail < 0.0f) {
                end_tail = 0.0f;
            }
            if (end_head < 0.0f) {
                end_head = 0.0f;
            }
            if (end_head > g_route_path.total_length) {
                end_head = g_route_path.total_length;
            }

            g_combined_window_active = 1;
            g_combined_start_tail_dist = start_tail;
            g_combined_start_head_dist = start_head;
            g_combined_end_tail_dist = end_tail;
            g_combined_end_head_dist = end_head;
            g_next_cam_pan_x = tx;
            g_next_cam_pan_y = ty;
            g_next_cam_rot = rot;
        }

        compute_slide_params();
        update_combined_camera();

        /* Crossfade: current roads in FBO 0 fade out, next roads in FBO 1 fade in (spatial) */
        {
            float pp = spatial_xfade();
            float base_alpha = render_get_global_alpha();

            /* Pass 1: composite current maneuver roads (in FBO 0) fading out */
            render_select_road_fbo(0);
            render_set_global_alpha(base_alpha * (1.0f - pp));
            render_composite();

            /* Reset depth so second composite doesn't fight first */
            render_reset_depth();

            /* Pass 2: draw next maneuver masks into FBO 1, composite fading in. */
            render_select_road_fbo(1);
            g_masks_only_mode = 1;
            if (scene_supplied(next_state)) {
                draw_supplied_scene(next_state, tx, ty, cos_r, sin_r);
            } else {
                render_push_mask_transform(tx, ty, cos_r, sin_r);
                DISPATCH_DRAW(next_state);
                render_pop_mask_transform();
            }
            g_masks_only_mode = 0;

            render_set_global_alpha(base_alpha * pp);
            render_composite();

            render_select_road_fbo(0);
            render_set_global_alpha(base_alpha);
        }

        if (!g_combined_window_active) {
            route_extrude_body();
        }
        route_draw_with_fade();
    }

#undef DISPATCH_DRAW

    if (g_route_debug) {
        rpath_draw_debug(&g_route_path, g_t_tail, g_t_head);
    }
}

static void camera_to_next(cr_stock_camera_pose_t *pose) {
    float units = cr_stock_original_units(), c = cosf(g_next_cam_rot), s = sinf(g_next_cam_rot);
    unsigned i;
    for (i = 0; i < 2; ++i) {
        float *p = i ? pose->target : pose->eye;
        float x = p[0] - g_next_cam_pan_x * units, y = p[1] - g_next_cam_pan_y * units;
        p[0] = c * x + s * y;
        p[1] = -s * x + c * y;
    }
}
void maneuver_commit_pushed_state(const maneuver_state_t *state) {
    (void)state;
    g_route_slide = g_anim_start = g_anim_target = 1;
    g_route_animating = 0;
    if (g_camera_animation.valid) {
        camera_to_next(&g_camera_animation.from);
        camera_to_next(&g_camera_animation.to);
        camera_to_next(&g_current_camera);
        apply_camera(&g_current_camera);
    }
    clear_combined_transition();
}
