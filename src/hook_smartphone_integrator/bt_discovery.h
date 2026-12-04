#ifndef SI_BT_DISCOVERY_H
#define SI_BT_DISCOVERY_H
#include "bt_bootstrap.h"
#include "child_lifecycle.h"
#include "records.h"
#include "wireless_payload.h"
#include "../common/carplay_session_channel.h"
struct si_bt_discovery_api {
    int (*live)(void *, const struct si_bt_source *); /* current AND accepted */
    int (*make)(void *, struct si_native_payload *, const struct si_wireless_identity *);
    void (*destroy)(void *, struct si_native_payload *);
    int (*resolve)(void *, struct si_native_payload *, uint32_t *);
    int (*same_row)(void *, uint32_t, const struct si_wireless_identity *);
    void (*publish_list)(void *);
    void *context;
};
/* SI-only WLAN row owner for authenticated BT offers. No native string objects are retained;
 * payloads use native make/destroy. */
struct si_bt_discovery {
    pthread_t owner;
    struct si_record_store *records;
    struct si_bt_discovery_api api;
    struct si_bt_event desired;
    struct si_bt_source row_source;
    struct si_wireless_identity row_identity;
    uint32_t id;
    unsigned wanted, materialized, failed;
};
int si_bt_discovery_init(struct si_bt_discovery *, struct si_record_store *,
                         const struct si_bt_discovery_api *);
/* Retains only an owned snapshot. NULL or shadow offer withdraws admission
 * immediately. Native row removal waits for poll(mutable=1), after cleanup. */
int si_bt_discovery_update(struct si_bt_discovery *, const struct si_bt_event *);
int si_bt_discovery_poll(struct si_bt_discovery *, unsigned mutable);
int si_bt_discovery_owns(struct si_bt_discovery *, uint32_t id);
/* Revalidates source/row on every call, including during deferred launch.
 * Outputs are untouched on refusal; USB row always takes precedence. */
int si_bt_discovery_select(struct si_bt_discovery *, uint32_t id, struct si_child_selection *,
                           struct cp_session_bootstrap *);
#endif
