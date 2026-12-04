#ifndef CM_GUIDANCE_H
#define CM_GUIDANCE_H
#include "../route_guidance/rgd_state.h"
#include "../../common/navigation/scene_decision.h"
typedef struct cp_guidance cp_guidance_t;
cp_guidance_t *cp_guidance_create(void);
void cp_guidance_destroy(cp_guidance_t *);
/* Sole transport-loop caller. Worker I/O never runs on the transport loop. */
const cp_scene_decision_t *cp_guidance_update(cp_guidance_t *, const struct rgd_state *, uint64_t);
#endif
