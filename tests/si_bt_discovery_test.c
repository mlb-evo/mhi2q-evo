/* Actual discovery/records, with explicit native-string/canonical boundary
 * fixtures. Real UnicodeString/MD5 ABI is covered by the saved firmware oracle. */
#include "../src/hook_smartphone_integrator/bt_discovery.h"
#include <assert.h>
#include <string.h>
static struct si_native_record row;
static unsigned exists, adds, removes, lists, makes, destroys, is_live = 1;
static struct si_bt_source current;
static struct si_record_store records;
static struct si_bt_discovery discovery;
static struct si_native_record *find(void *p, uint32_t id) {
    assert(p == &records);
    return exists && id == row.id ? &row : NULL;
}
static void add(void *p, uint32_t id, const struct si_native_payload *payload) {
    assert(p == &records && !exists);
    exists = 1;
    row.id = id;
    row.payload = *payload;
    ++adds;
}
static void copy(struct si_native_payload *to, const struct si_native_payload *from) {
    *to = *from;
}
static void remove_row(void *p, uint32_t id) {
    assert(p == &records && exists && id == row.id &&
           row.payload.connection == SI_NATIVE_CONNECTION_WLAN);
    exists = 0;
    ++removes;
}
static int live(void *p, const struct si_bt_source *source) {
    (void)p;
    return is_live && source->epoch == current.epoch && source->generation == current.generation &&
           cp_process_identity_same(&source->process, &current.process);
}
static int make(void *p, struct si_native_payload *out, const struct si_wireless_identity *s) {
    (void)p;
    assert(s->serial_size && s->serial_size < sizeof(out->serial));
    memset(out, 0, sizeof(*out));
    out->connection = SI_NATIVE_CONNECTION_WLAN;
    out->method = SI_NATIVE_METHOD_CARPLAY;
    memcpy(out->serial, s->serial, s->serial_size);
    memcpy(out->name, s->name, s->name_size);
    ++makes;
    return 1;
}
static void destroy(void *p, struct si_native_payload *payload) {
    (void)p;
    (void)payload;
    ++destroys;
}
static int resolve(void *p, struct si_native_payload *payload, uint32_t *id) {
    (void)p;
    assert(payload->connection == SI_NATIVE_CONNECTION_WLAN);
    *id = 9;
    return 1;
}
static int same_row(void *p, uint32_t id, const struct si_wireless_identity *s) {
    (void)p;
    return find(&records, id) && !memcmp(row.payload.serial, s->serial, s->serial_size) &&
           row.payload.serial[s->serial_size] == 0;
}
static void publish(void *p) {
    (void)p;
    ++lists;
}
static struct si_bt_event offer(uint64_t epoch, uint64_t generation) {
    struct si_bt_event e = {0};
    e.kind = SI_BT_OFFER;
    e.source.epoch = epoch;
    e.source.generation = generation;
    e.source.process.peer.pid = 123;
    e.source.process.birth = 456;
    memset(e.bootstrap.token, 'a', sizeof(e.bootstrap.token));
    e.bootstrap.ip[0] = 192;
    e.bootstrap.ip[3] = 1;
    e.bootstrap.device[0] = 2;
    e.bootstrap.address[0] = 4;
    e.bootstrap.serial[0] = 'S';
    e.bootstrap.serial_size = 1;
    memcpy(e.bootstrap.name, "Phone", 5);
    e.bootstrap.name_size = 5;
    return e;
}
int main(void) {
    const struct si_record_api record_api = {find, add, copy, remove_row};
    const struct si_bt_discovery_api api = {live, make, destroy, resolve, same_row, publish, NULL};
    assert(si_records_init(&records, &records, &record_api) &&
           si_bt_discovery_init(&discovery, &records, &api));
    struct si_bt_event e = offer(1, 7);
    current = e.source;
    is_live = 0;
    assert(si_bt_discovery_update(&discovery, &e) && si_bt_discovery_poll(&discovery, 1) &&
           !exists);
    is_live = 1;
    assert(si_bt_discovery_update(&discovery, &e));
    e.bootstrap.serial[0] = 'X';
    assert(si_bt_discovery_poll(&discovery, 0) && !exists);
    assert(si_bt_discovery_poll(&discovery, 1) && exists && adds == 1 && lists == 1 &&
           row.payload.serial[0] == 'S');
    struct si_child_selection selection = {0};
    struct cp_session_bootstrap grant = {0};
    assert(si_bt_discovery_select(&discovery, 9, &selection, &grant) &&
           selection.transport == SI_CHILD_WLAN && selection.epoch == 1 &&
           selection.generation == 7);
    assert(grant.owner_pid == 123 && grant.owner_birth == 456 && grant.bootstrap.serial[0] == 'S');
    assert(si_bt_discovery_poll(&discovery, 1) && adds == 1 && lists == 1);
    is_live = 0;
    selection.device = 77;
    grant.owner_pid = 77;
    assert(!si_bt_discovery_select(&discovery, 9, &selection, &grant) && selection.device == 77 &&
           grant.owner_pid == 77);
    assert(si_bt_discovery_poll(&discovery, 0) && exists && !removes);
    assert(si_bt_discovery_poll(&discovery, 1) && !exists && removes == 1);
    is_live = 1;
    e = offer(2, 8);
    current = e.source;
    /* Retain native USB for the same canonical phone, then rematerialize WLAN. */
    exists = 1;
    row.id = 9;
    row.payload.connection = SI_NATIVE_CONNECTION_USB;
    assert(si_bt_discovery_update(&discovery, &e) && si_bt_discovery_poll(&discovery, 1) &&
           row.payload.connection == SI_NATIVE_CONNECTION_USB);
    assert(!si_bt_discovery_select(&discovery, 9, &selection, &grant));
    exists = 0;
    assert(si_bt_discovery_poll(&discovery, 1) && adds == 2);
    e = offer(3, 9);
    current = e.source;
    assert(si_bt_discovery_update(&discovery, &e) &&
           !si_bt_discovery_select(&discovery, 9, &selection, &grant));
    assert(si_bt_discovery_poll(&discovery, 0) && removes == 1);
    assert(si_bt_discovery_poll(&discovery, 1) && removes == 2 && adds == 3);
    assert(si_bt_discovery_select(&discovery, 9, &selection, &grant) && selection.epoch == 3);
    /* Late cleanup must not remove a foreign replacement or USB row. */
    row.payload.serial[0] = 'F';
    assert(si_bt_discovery_update(&discovery, NULL) && si_bt_discovery_poll(&discovery, 1) &&
           exists && removes == 2);
    assert(makes == destroys);
    return 0;
}
