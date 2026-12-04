#include "../src/hook_smartphone_integrator/dispatch_boundary.h"
#include <assert.h>
#include <string.h>

static struct si_dispatch_boundary boundary;
static unsigned order[16], count, nested;
static unsigned creator, event, foreign;
enum { BEFORE = 1, MAIN = 2, TAIL = 3, AFTER = 4 };
static void before(void *context) {
    assert(context == &count);
    order[count++] = BEFORE;
}
static void after(void *context, int result) {
    assert(context == &count && result == 17);
    assert(order[count - 1] == TAIL);
    order[count++] = AFTER;
}
static int stock(void *owner, const void *shared) {
    assert((owner == &creator || owner == &foreign) && shared == &event);
    order[count++] = MAIN;
    if (nested) {
        nested = 0;
        assert(si_dispatch_call(&boundary, owner, shared) == 17);
    }
    order[count++] = TAIL;
    return 17;
}
static void *worker(void *unused) {
    (void)unused;
    assert(si_dispatch_call(&boundary, &creator, &event) == 17);
    return NULL;
}
int main(void) {
    struct si_dispatch_api api = {stock, before, after};
    pthread_t thread;
    static const unsigned simple[] = {BEFORE, MAIN, TAIL, AFTER};
    static const unsigned recursive[] = {BEFORE, MAIN, MAIN, TAIL, TAIL, AFTER};
    assert(si_dispatch_init(&boundary, &creator, &api, &count));
    assert(si_dispatch_call(&boundary, &creator, &event) == 17);
    assert(count == 4 && !memcmp(order, simple, sizeof(simple)) && !boundary.depth);
    count = 0;
    nested = 1;
    assert(si_dispatch_call(&boundary, &creator, &event) == 17);
    assert(count == 6 && !memcmp(order, recursive, sizeof(recursive)) && !boundary.depth);
    count = 0;
    assert(si_dispatch_call(&boundary, &foreign, &event) == 17);
    assert(count == 2 && order[0] == MAIN && order[1] == TAIL);
    count = 0;
    assert(!pthread_create(&thread, NULL, worker, NULL));
    assert(!pthread_join(thread, NULL));
    assert(count == 2 && order[0] == MAIN && order[1] == TAIL && !boundary.depth);
    return 0;
}
