#include "../src/hook_smartphone_integrator/p5092_identity.h"
#include <assert.h>
#include <string.h>

static unsigned deny, enabled, checks, coding;
static int context;
static unsigned blacklisted(void *p, unsigned method, unsigned vendor, unsigned product) {
    assert(p == &context && method == 2 && vendor == 0x5ac && product == 0x12a8);
    checks++;
    return deny;
}
static unsigned allowed(void *p, unsigned method, unsigned apple) {
    assert(p == &context && method == 2 && apple == 1);
    coding++;
    return enabled;
}
int main(void) {
    /* Literal P5092 payload vector: USB + Apple VID/PID; support mask is still
     * zero here because stock insertion computes it after addUniqueID. */
    unsigned char payload[0x18] = {0, 0, 0, 0, 0, 0, 0, 0, 0xac, 5, 0xa8, 0x12,
                                   0, 0, 0, 0, 0, 0, 0, 0, 1,    0, 0,    0};
    unsigned char original[sizeof(payload)];
    const struct si_identity_queries q = {blacklisted, allowed};
    memcpy(original, payload, sizeof(payload));
    enabled = 1;
    assert(si_identity_is_usb_carplay(&q, &context, payload));
    assert(checks == 1 && coding == 1 && !memcmp(original, payload, sizeof(payload)));
    deny = 1;
    assert(!si_identity_is_usb_carplay(&q, &context, payload) && coding == 1);
    deny = enabled = 0;
    assert(!si_identity_is_usb_carplay(&q, &context, payload));
    assert(coding == 2);
    enabled = 1;
    payload[0x14] = 2;
    assert(!si_identity_is_usb_carplay(&q, &context, payload));
    payload[0x14] = 1;
    payload[8] = 0xad;
    assert(!si_identity_is_usb_carplay(&q, &context, payload));
    assert(checks == 3 && coding == 2); /* Other paths never query/override. */
    assert(!si_identity_is_usb_carplay(NULL, &context, payload));
    return 0;
}
