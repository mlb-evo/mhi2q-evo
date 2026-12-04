#include "bt_discovery.h"
#include "p5092_md5.h"
#include <string.h>
typedef char bt_serial_fits_md5_identity
    [(unsigned)CP_BT_SERIAL_MAX_BYTES <= (unsigned)SI_MD5_SERIAL_MAX_BYTES ? 1 : -1];
static int on_si(struct si_bt_discovery *d) {
    return d && pthread_equal(d->owner, pthread_self()) && !d->failed;
}
static int same(const struct si_bt_source *a, const struct si_bt_source *b) {
    return a->epoch && a->generation && a->epoch == b->epoch && a->generation == b->generation &&
           cp_process_identity_same(&a->process, &b->process);
}
static int live(struct si_bt_discovery *d) {
    return d->wanted && d->api.live(d->api.context, &d->desired.source);
}
int si_bt_discovery_init(struct si_bt_discovery *d, struct si_record_store *records,
                         const struct si_bt_discovery_api *api) {
    if (!d || !records || !pthread_equal(records->event_thread, pthread_self()) || !api ||
        !api->live || !api->make || !api->destroy || !api->resolve || !api->same_row ||
        !api->publish_list)
        return 0;
    memset(d, 0, sizeof(*d));
    d->owner = pthread_self();
    d->records = records;
    d->api = *api;
    d->id = UINT32_MAX;
    return 1;
}
int si_bt_discovery_update(struct si_bt_discovery *d, const struct si_bt_event *offer) {
    if (!on_si(d))
        return 0;
    d->wanted = 0;
    memset(&d->desired, 0, sizeof(d->desired));
    if (!offer) {
        return 1;
    }
    if (offer->kind != SI_BT_OFFER || !offer->source.epoch || !offer->source.generation ||
        !cp_bt_bootstrap_valid(&offer->bootstrap) || !offer->source.process.birth ||
        offer->source.process.peer.pid <= 1 || !d->api.live(d->api.context, &offer->source))
        return 1;
    d->desired = *offer;
    d->wanted = 1;
    return 1;
}
int si_bt_discovery_owns(struct si_bt_discovery *d, uint32_t id) {
    if (!on_si(d) || !d->materialized || d->id != id)
        return 0;
    const struct si_native_record *row = d->records->api.find(d->records->proxy, id);
    return row && row->id == id && row->payload.connection == SI_NATIVE_CONNECTION_WLAN &&
           d->api.same_row(d->api.context, id, &d->row_identity);
}
static int retire(struct si_bt_discovery *d) {
    if (si_bt_discovery_owns(d, d->id)) {
        if (si_records_withdraw(d->records, d->id, 0) != SI_RECORD_APPLIED)
            return 0;
        d->api.publish_list(d->api.context);
    }
    d->materialized = 0;
    d->id = UINT32_MAX;
    memset(&d->row_source, 0, sizeof(d->row_source));
    memset(&d->row_identity, 0, sizeof(d->row_identity));
    return 1;
}
int si_bt_discovery_poll(struct si_bt_discovery *d, unsigned mutable) {
    if (!on_si(d) || mutable > 1)
        return 0;
    unsigned valid = live(d);
    if (!mutable)
        return 1;
    if (d->materialized && (!valid || !same(&d->desired.source, &d->row_source)))
        if (!retire(d)) {
            d->failed = 1;
            return 0;
        }
    if (!valid)
        return 1;
    if (si_bt_discovery_owns(d, d->id))
        return 1;
    struct si_wireless_identity identity = {0};
    const struct cp_bt_bootstrap *b = &d->desired.bootstrap;
    identity.serial_size = b->serial_size;
    identity.name_size = b->name_size;
    memcpy(identity.serial, b->serial, b->serial_size);
    memcpy(identity.name, b->name, b->name_size);
    struct si_native_payload payload;
    if (!d->api.make(d->api.context, &payload, &identity)) {
        d->failed = 1;
        return 0;
    }
    uint32_t id = UINT32_MAX;
    int ok = d->api.resolve(d->api.context, &payload, &id) && id && id != UINT32_MAX;
    if (ok) {
        const struct si_native_record *row = d->records->api.find(d->records->proxy, id);
        if (row && row->payload.connection == SI_NATIVE_CONNECTION_USB) {
            /* Same canonical phone is already USB. Do not overwrite it. */
            d->api.destroy(d->api.context, &payload);
            return 1;
        }
        if (row && row->id != id)
            ok = 0;
        if (row && !d->api.same_row(d->api.context, id, &identity)) {
            ok = 0;
        }
        if (ok)
            ok = si_records_upsert(d->records, id, &payload, 0) == SI_RECORD_APPLIED &&
                 d->api.same_row(d->api.context, id, &identity);
        if (ok) {
            d->id = id;
            d->materialized = 1;
            d->row_source = d->desired.source;
            d->row_identity = identity;
            d->api.publish_list(d->api.context);
        }
    }
    d->api.destroy(d->api.context, &payload);
    if (!ok)
        d->failed = 1;
    return ok;
}
int si_bt_discovery_select(struct si_bt_discovery *d, uint32_t id, struct si_child_selection *out,
                           struct cp_session_bootstrap *grant) {
    if (!on_si(d) || !out || !grant || !live(d) || !same(&d->desired.source, &d->row_source) ||
        !si_bt_discovery_owns(d, id))
        return 0;
    struct cp_session_bootstrap b = {0};
    const struct cp_process_identity *process = &d->desired.source.process;
    b.owner_pid = process->peer.pid;
    b.owner_uid = process->peer.uid;
    b.owner_gid = process->peer.gid;
    b.owner_birth = process->birth;
    b.bootstrap = d->desired.bootstrap;
    if (!cp_session_bootstrap_valid(&b))
        return 0;
    const struct si_child_selection selection = {SI_CHILD_WLAN, id, d->desired.source.epoch,
                                                 d->desired.source.generation};
    *out = selection;
    *grant = b;
    return 1;
}
