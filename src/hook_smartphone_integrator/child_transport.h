#ifndef SI_CHILD_TRANSPORT_H
#define SI_CHILD_TRANSPORT_H
#include "callback_gate.h"
#include "../common/carplay_session_channel.h"
#include <sys/types.h>

struct si_child_channel;
enum si_child_transport_ready {
    SI_CHILD_TRANSPORT_FAILED = -1,
    SI_CHILD_TRANSPORT_PREPARING = 0,
    SI_CHILD_TRANSPORT_READY = 1
};
/* SI thread only. A process-lifetime listener for managed child sessions.
 * Startup performs a real local credential self-test before ready. No native
 * registration/ownership may be changed while PREPARING or FAILED. Existing
 * nodes are never removed to make bind succeed. Gate/wake outlive stop/join. */
struct si_child_channel *si_child_transport_start(struct si_callback_gate *, const char *path);
/* Same startup/ownership checks; preserves errno through failed cleanup and
 * reports a static operation tag, cleared on successful listener creation. */
struct si_child_channel *si_child_transport_start_diagnostic(struct si_callback_gate *,
                                                             const char *path,
                                                             const char **failure_stage);

enum si_child_transport_ready si_child_transport_ready(struct si_child_channel *);
/* SI-only: actual native launch descriptor/source, never a requested PID.
 * One grant/connection per launch, no reconnect after ACK/loss. */
int si_child_transport_publish(struct si_child_channel *, const struct si_callback_source *,
                               const struct cp_session_descriptor *, uid_t child_uid);
/* Snapshot supplied by SI after validating a current accepted BT source. */
int si_child_transport_publish_bootstrap(struct si_child_channel *,
                                         const struct si_callback_source *,
                                         const struct cp_session_descriptor *, uid_t child_uid,
                                         const struct cp_session_bootstrap *);
/* SI-only current launch snapshot. Never reads a ready/marker file. */
int si_child_transport_listener(struct si_child_channel *, const struct si_callback_source *,
                                struct cp_bt_listener *, unsigned *ready);
int si_child_transport_retire(struct si_child_channel *, const struct si_callback_source *);
int si_child_transport_drained(struct si_child_channel *);
/* Route only PARAMETERS_ACCEPTED/CHANNEL_LOST registered callbacks here, on SI drain. */
int si_child_transport_validate(void *, const struct si_callback_source *, enum si_callback_kind,
                                uint64_t registration);
int si_child_transport_stop(struct si_child_channel *);
/* Process shutdown, foreign-safe; serialization joins the producer once. */
int si_child_transport_shutdown(struct si_child_channel *);
/* After stop/join, gate drain and removal from the process validator router. */
int si_child_transport_destroy(struct si_child_channel *);
#endif
