#ifndef SI_MANAGED_PROFILE_H
#define SI_MANAGED_PROFILE_H
/* Read-only full-file match against reviewed build input. This selects launch
 * policy, never substitutes for native/transport admission. No config writes. */
#define SI_MANAGED_PROFILE_PATH "/mnt/system/etc/eso/production/smartphone_integrator.json"
int si_managed_profile_matches(const char *path);
#endif
