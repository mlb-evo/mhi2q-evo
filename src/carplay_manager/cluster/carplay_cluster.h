#ifndef CM_CARPLAY_CLUSTER_H
#define CM_CARPLAY_CLUSTER_H
#include <stddef.h>
#include <stdint.h>
/* One transport-scoped owner composes navigation and phone publishers over one
 * Java CPHB connection. Neither domain owns the other domain's state/lifetime. */
struct carplay_cluster;
struct cp_nav_fix;
struct iap2_phone_state;
struct cp_playback_command;
struct carplay_cluster *carplay_cluster_start(void);
void carplay_cluster_stop(struct carplay_cluster *);
void carplay_cluster_begin(struct carplay_cluster *);
void carplay_cluster_reset(struct carplay_cluster *, const char *reason);
void carplay_cluster_receive_route(struct carplay_cluster *, unsigned id, const unsigned char *,
                                   size_t, uint64_t now);
void carplay_cluster_update_phone(struct carplay_cluster *, const struct iap2_phone_state *);
void carplay_cluster_receive_lists(struct carplay_cluster *, const unsigned char *, size_t);
size_t carplay_cluster_phone_command(struct carplay_cluster *, uint64_t now, int admitted,
                                     unsigned char *, size_t);
void carplay_cluster_tick(struct carplay_cluster *, uint64_t now, const struct cp_nav_fix *);
int carplay_cluster_playback_allowed(const struct carplay_cluster *);
void carplay_cluster_playback_park(struct carplay_cluster *, int allowed);
unsigned carplay_cluster_playback(struct carplay_cluster *, uint64_t key, uint64_t stream,
                                  const struct cp_playback_command *, uint64_t now);
unsigned carplay_cluster_playback_poll(struct carplay_cluster *, uint64_t key, uint64_t now);
size_t carplay_cluster_playback_event(struct carplay_cluster *, const unsigned char **,
                                      uint64_t *stream);
size_t carplay_cluster_playback_reply(struct carplay_cluster *, uint64_t key,
                                      const unsigned char **, uint64_t *stream);
void carplay_cluster_playback_close(struct carplay_cluster *, uint64_t stream);
#endif
