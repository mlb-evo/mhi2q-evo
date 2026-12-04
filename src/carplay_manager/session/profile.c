#include "profile.h"
#include "../../common/async_log.h"
enum cp_profile_update cp_profile_offer(struct cp_profile_state *p, uint64_t generation) {
    if (generation == p->generation) {
        return CP_PROFILE_CURRENT;
    }
    if (!p->frozen) {
        return CP_PROFILE_APPLY;
    }
    if (p->deferred != generation) {
        cp_log_printf("dsicarplay=configuration_deferred generation=%llu current=%llu\n",
                      (unsigned long long)generation, (unsigned long long)p->generation);
        p->deferred = generation;
    }
    return CP_PROFILE_DEFERRED;
}
void cp_profile_applied(struct cp_profile_state *p, uint64_t generation) {
    p->generation = generation;
    cp_log_printf("dsicarplay=configuration_applied generation=%llu scope=info_profile\n",
                  (unsigned long long)generation);
}
void cp_profile_freeze(struct cp_profile_state *p) {
    p->frozen = 1;
}
void cp_profile_thaw(struct cp_profile_state *p) {
    p->frozen = 0;
}
