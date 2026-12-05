#ifndef CM_VIEW_SELECTION_H
#define CM_VIEW_SELECTION_H
#include "../../common/navigation/scene_decision.h"
#include "../../common/navigation/exit_topology.h"
#include "../../common/navigation/guidance_diagram.h"
/* Availability is supplied by the semantic owner, never guessed by graphics. */
#define CP_VIEW_AVAILABLE(view) (1u << (view))
#define CP_VIEW_AVAILABLE_ALL ((1u << CP_VIEW_COUNT) - 2u)
cp_guidance_view_t cp_guidance_select_view(unsigned available);
/* Narrow project availability: explicit straight lanes for FOLLOW/NO_TURN only.
 * Output is physically ordered; failure leaves the raw overlay unchanged. */
unsigned cp_guidance_straight_lanes(unsigned type, cr_lane_guidance_t *lanes);
/* Native 1369194 -> A2532C lane affiliation, on already resolved OEM direction
 * identifiers. No phone-angle quantization or new ExitView admission rule.
 * Also retains exact member bits when a native envelope contains holes.
 * Missing direction succeeds with {-1,-1,0}; invalid inputs preserve output. */
int cp_guidance_exit_lane_span(const unsigned *directions, size_t count, unsigned direction,
                               cp_exit_lane_span_t *out);
/* Manager-only mapping into the reviewed ordinary ExitView profile. Raw lane
 * angles remain in the independent lane snapshot; the fan contains resolved
 * native branch IDs. Failure preserves both caller-owned outputs. */
int cp_guidance_resolve_fan(unsigned type, unsigned has_exit, int exit_angle, cr_lane_guidance_t *,
                            cp_exit_lane_fan_t *);
/* Selected maneuver plus distinct phone/lane continuations, in degrees. Does
 * not acquire a map or claim that a schematic axis is a verified PSF road. */
int cp_guidance_resolve_diagram(int exit_angle, const int *sides, unsigned count,
                                const cr_lane_guidance_t *, cp_guidance_diagram_t *);
/* A missing maneuver angle can use the phone's unique highlighted lane angle;
 * family/side compatibility is checked, without manufacturing map evidence. */
int cp_guidance_selected_angle(unsigned type, unsigned has_exit, int exit_angle,
                               const cr_lane_guidance_t *, int *out);
#endif
