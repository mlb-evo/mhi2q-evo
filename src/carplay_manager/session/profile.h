#ifndef CARPLAY_SESSION_PROFILE_H
#define CARPLAY_SESSION_PROFILE_H
#include <stdint.h>
/* One /info profile freeze policy for USB and WLAN (user-approved,
 * 2026-11-08, the former WLAN one): a newer HMI configuration generation
 * replaces the receiver profile until the phone has been sent /info or has
 * sent SETUP; after that it is deferred to the next control session, so the
 * phone never sees capabilities change under an active session. */
struct cp_profile_state {
    uint64_t generation, deferred;
    unsigned frozen;
};
enum cp_profile_update {
    CP_PROFILE_CURRENT,  /* generation already applied */
    CP_PROFILE_DEFERRED, /* frozen: keep the applied profile */
    CP_PROFILE_APPLY     /* rebuild from this generation, then cp_profile_applied */
};
enum cp_profile_update cp_profile_offer(struct cp_profile_state *, uint64_t generation);
void cp_profile_applied(struct cp_profile_state *, uint64_t generation);
/* /info sent or SETUP received. */
void cp_profile_freeze(struct cp_profile_state *);
/* Control session end: the next session takes the newest generation. */
void cp_profile_thaw(struct cp_profile_state *);
#endif
