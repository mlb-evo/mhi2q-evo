#include "../src/hook_smartphone_integrator/records.h"
#include <assert.h>
#include <string.h>

struct fixture {
    struct si_native_record row;
    unsigned exists, adds, copies, removes, reject_add;
};
static struct si_native_record *find(void *opaque, uint32_t id) {
    struct fixture *f = opaque;
    return f->exists && f->row.id == id ? &f->row : NULL;
}
static void add(void *opaque, uint32_t id, const struct si_native_payload *p) {
    struct fixture *f = opaque;
    f->adds++;
    if (!f->reject_add) {
        assert(!f->exists);
        f->exists = 1;
        f->row.id = id;
        f->row.payload = *p; /* Only fixture strings are trivial byte arrays. */
    }
}
static unsigned copies;
static void copy(struct si_native_payload *destination, const struct si_native_payload *source) {
    copies++;
    *destination = *source;
}
static void remove_row(void *opaque, uint32_t id) {
    struct fixture *f = opaque;
    assert(f->exists && f->row.id == id);
    f->removes++;
    f->exists = 0;
}
static void *wrong_thread(void *opaque) {
    struct si_record_store *s = opaque;
    struct si_native_payload p = {0};
    assert(si_records_upsert(s, 7, &p, 0) == SI_RECORD_FAILED);
    assert(si_records_withdraw(s, 7, 0) == SI_RECORD_FAILED);
    return NULL;
}
int main(void) {
    struct fixture f = {0};
    struct si_record_store s;
    struct si_native_payload payload = {0};
    const struct si_record_api api = {find, add, copy, remove_row};
    pthread_t worker;
    payload.connection = 2;
    payload.method = 2;
    payload.usb_stack_index = -1;
    assert(si_records_init(&s, &f, &api));
    assert(si_records_upsert(&s, 7, &payload, 0) == SI_RECORD_APPLIED);
    assert(f.adds == 1 && !copies && f.row.payload.connection == 2);
    payload.test_state = 2;
    assert(si_records_upsert(&s, 7, &payload, 0) == SI_RECORD_APPLIED);
    assert(f.adds == 1 && copies == 1 && f.row.payload.test_state == 2);
    assert(!pthread_create(&worker, NULL, wrong_thread, &s));
    assert(!pthread_join(worker, NULL));
    assert(f.adds == 1 && copies == 1 && !f.removes);
    assert(si_records_upsert(&s, 7, &payload, 1) == SI_RECORD_USB_RETAINED);
    assert(si_records_withdraw(&s, 7, 1) == SI_RECORD_USB_RETAINED);
    f.row.payload.connection = 1;
    assert(si_records_withdraw(&s, 7, 0) == SI_RECORD_USB_RETAINED);
    f.row.payload.connection = 2;
    assert(si_records_withdraw(&s, 7, 0) == SI_RECORD_APPLIED);
    assert(f.removes == 1 && !f.exists);
    assert(si_records_withdraw(&s, 7, 0) == SI_RECORD_APPLIED);
    f.reject_add = 1;
    assert(si_records_upsert(&s, 8, &payload, 0) == SI_RECORD_FAILED);
    return 0;
}
