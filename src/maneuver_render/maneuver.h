/*
 * Maneuver icon rendering for CarPlay cluster widget.
 *
 * Collapsed icon types -- one per unique visual icon.
 * BAP descriptor -> ICON_* mapping done in Java; legacy clients remain supported.
 *
 * junction_angles[] serves double duty:
 *   ICON_TURN / ICON_APPROACH: side street angles at the junction
 *   ICON_ROUNDABOUT: side road angles around the ring
 *
 * Copyright (c) 2026 LuKa (@LuKa_dev)
 */

#ifndef CR_MANEUVER_H
#define CR_MANEUVER_H

#include "route_path.h"
#include "protocol.h"
#include "distance_guidance.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "../common/navigation/maneuver_state.h"

/* Exit point of a maneuver path (for chaining). */
typedef struct {
    float x, y;    /* exit point in local maneuver coords */
    float heading; /* exit heading in radians (math convention) */
} maneuver_exit_t;

/* Get the exit point and heading for a maneuver (pure computation). */
maneuver_exit_t maneuver_get_exit(const maneuver_state_t *state);

/* Build route path segments for a maneuver (no extend/densify/extrude).
 * Used for path chaining during transitions. */
void maneuver_build_route(const maneuver_state_t *state, route_path_t *path);
float maneuver_builtin_elevation(const maneuver_state_t *state);
/* Optional prebuilt scene source, using the SAME route/camera transition engine.
 * Paths and masks must share coordinates with settled camera at (0,0).
 * paint_masks draws only road/route masks, with the supplied rigid transform.
 * Snapshots must remain immutable throughout a push. Road painting requires
 * a provider; NULL does not restore retired road geometry. */
typedef struct {
    void *context;
    void (*build_route)(void *context, const maneuver_state_t *state, route_path_t *path);
    void (*paint_masks)(void *context, const maneuver_state_t *state, float tx, float ty,
                        float cos_r, float sin_r);
    float route_base_y, route_top_y;
    float (*road_reach)(void *context, const maneuver_state_t *state, int entrance);
    /* Per-state scene availability. A declined scene invalidates the frame. */
    int (*handles)(void *context, const maneuver_state_t *state);
    /* Scene-specific overlap lift, shared by framing and the native mesh engine. */
    float (*elevation)(void *context, const maneuver_state_t *state);
} maneuver_scene_provider_t;
void maneuver_set_scene_provider(const maneuver_scene_provider_t *provider);
/* Conservative world-space bounds needed to render any two-maneuver transition masks. */
void maneuver_get_transition_mask_bounds(float *out_abs_x, float *out_abs_y);

/* Draw the maneuver icon for the given state.
 * next_state: if non-NULL and pushing, builds combined path for seamless transition. */
void maneuver_prepare_frame(const maneuver_state_t *state, const maneuver_state_t *next_state);
void maneuver_draw(const maneuver_state_t *state, const maneuver_state_t *next_state);
/* Common clock and complete settled layer for cross-family composition. */
void maneuver_tick_animation(void);
float maneuver_handoff_fraction(void);
void maneuver_draw_settled(const maneuver_state_t *, cr_distance_t distance, float alpha);

void maneuver_set_distance(cr_distance_t current, cr_distance_t next);

/* Route path animation control. */
int maneuver_is_animating(void); /* 1 while transition animation running (for engine state) */
int maneuver_needs_redraw(void); /* 1 while any animation needs continuous rendering */
int maneuver_is_presentationally_settled(void);
void maneuver_set_slide(float t); /* set slide manually (stops auto-anim) */
float maneuver_get_slide(void);   /* get current slide value */

/* Push-out transition: slide the blue path forward through the exit.
 * On completion, maneuver_is_pushing() returns 0 -- caller should then
 * commit the new maneuver with maneuver_commit_pushed_state(). */
uint32_t maneuver_handoff_duration_ms(void); /* Original XML AnimationTime. */
void maneuver_start_push(void);              /* begin push-out (slide 1->2) */
int maneuver_is_pushing(void);               /* 1 while push-out running */
void maneuver_commit_pushed_state(const maneuver_state_t *state);

/* Debug overlay toggle. */
void maneuver_toggle_debug(void); /* toggle path debug overlay */
int maneuver_is_debug(void);      /* 1 if debug overlay active */

#ifdef __cplusplus
}
#endif

#endif /* CR_MANEUVER_H */
