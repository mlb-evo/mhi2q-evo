#include "../src/carplay_manager/wlan/lifetime.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    uint64_t start = 7645;
    uint64_t bounded = wr_lifetime_deadline(start, 420);
    assert(bounded == 427645);
    assert(!wr_lifetime_expired(bounded, 427644));
    assert(wr_lifetime_expired(bounded, 427645));
    assert(!wr_lifetime_has_budget(bounded, bounded + 1, 40000));
    assert(wr_lifetime_has_budget(bounded, bounded - 40000, 40000));
    assert(!wr_lifetime_has_budget(bounded, bounded - 39999, 40000));
    uint64_t service = wr_lifetime_deadline(start, 0);
    assert(!service);
    assert(!wr_lifetime_expired(service, 427645));
    assert(!wr_lifetime_expired(service, start + 86400000));
    assert(wr_lifetime_has_budget(service, start + 86400000, 40000));
    puts("Receiver lifetime: bounded expiry, no underflow, service beyond420s and SAP budget "
         "passed");
    return 0;
}
