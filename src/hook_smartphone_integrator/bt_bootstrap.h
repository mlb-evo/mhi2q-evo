#ifndef SI_BT_BOOTSTRAP_H
#define SI_BT_BOOTSTRAP_H
#include "../common/carplay_bt_channel.h"
struct si_bt_bootstrap;
struct si_bt_source {
    uint64_t epoch, generation;
    struct cp_process_identity process;
};
enum si_bt_event_kind { SI_BT_OFFER, SI_BT_LOST };
struct si_bt_event {
    enum si_bt_event_kind kind;
    struct si_bt_source source;
    struct cp_bt_bootstrap bootstrap;
};
/* Start on SI, after process logger/scheduler. Worker only authenticates and
 * queues owned values; it never touches controller/native state. One reserved
 * queue slot retains loss even when the offer has not yet been consumed. */
struct si_bt_bootstrap *si_bt_bootstrap_start(const char *path, uid_t bt_uid, int (*wake)(void *),
                                              void *context);
int si_bt_bootstrap_take(struct si_bt_bootstrap *, struct si_bt_event *);
/* Always recheck before using a retained bootstrap. Loss invalidates source
 * immediately, independently of when SI receives the queued LOST event. */
int si_bt_bootstrap_current(struct si_bt_bootstrap *, const struct si_bt_source *);
/* SI-only request; worker revalidates the peer and writes bootstrap ACK. */
/* Current offer has passed worker acceptance/revalidation; ACK may still be
 * in flight. Requires current() as well and is false immediately on loss. */
int si_bt_bootstrap_accepted(struct si_bt_bootstrap *, const struct si_bt_source *);
/* SI-only coalesced mailbox. Worker serializes status with ACK/heartbeat.
 * Must be current accepted BT source; no native pointers cross worker. */
int si_bt_bootstrap_listener(struct si_bt_bootstrap *, const struct si_bt_source *,
                             const struct cp_bt_listener *, unsigned ready);
int si_bt_bootstrap_accept(struct si_bt_bootstrap *, const struct si_bt_source *);
/* Foreign-safe serialized stop/join. Keeps queued events for SI drain. */
int si_bt_bootstrap_stop(struct si_bt_bootstrap *);
/* SI-only after stop/join and draining all events; scheduler outlives worker. */
int si_bt_bootstrap_destroy(struct si_bt_bootstrap *);
#endif
