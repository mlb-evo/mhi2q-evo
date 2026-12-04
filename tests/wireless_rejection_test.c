#include <assert.h>
#include <stdio.h>
#include "../src/hook_btstack/bt_iap2_wireless_identity.h"
struct iap2_bt_link;
static void bt_wireless_runtime_message(struct iap2_bt_link *, unsigned, const unsigned char *,
                                        unsigned);
#include "../src/common/iap2/iap2_bt_link.h"
static void bt_wireless_runtime_message(struct iap2_bt_link *p, unsigned id, const unsigned char *b,
                                        unsigned n) {
    (void)p;
    (void)id;
    (void)b;
    (void)n;
}
int main(void) {
    struct iap2_bt_link p;
    const unsigned char single[] = {'@', '@', 0, 10, 0x1d, 3, 0, 4, 0, 17};
    const unsigned char nested[] = {'@', '@', 0, 14, 0x1d, 3, 0, 8, 0, 24, 0, 4, 0, 5};
    unsigned char bad[sizeof(single)];
    {
        unsigned char out[128] = {'@', '@', 0, 10, 0x1d, 1, 0, 4, 0, 17};
        const unsigned char wireless[] = {0, 4, 0, 24};
        assert(!bt_iap2_extend_wireless_identity(out, 10, 31, wireless, 4));
        assert(bt_iap2_extend_wireless_identity(out, 10, sizeof(out), wireless, 4) == 32);
        assert(out[7] == 22 && out[13] == 4 && out[27] == 5 && out[31] == 24);
    }
    {
        unsigned char out[128] = {
            '@', '@', 0,   44,  0x1d, 1,   0,   38, 0, 17, 0, 6, 0, 0,  0, 1, 0, 14, 0, 1, 'B', 'l',
            'u', 'e', 't', 'o', 'o',  't', 'h', 0,  0, 4,  0, 2, 0, 10, 0, 3, 1, 2,  3, 4, 5,   6};
        const unsigned char wireless[] = {0, 4, 0, 24}, address[] = {1, 2, 3, 4, 5, 6};
        assert(bt_iap2_extend_wireless_identity(out, 44, sizeof(out), wireless, 4) == 66);
        assert(out[7] == 56 && out[3] == 66 && !memcmp(out + 38, address, 6));
    }
    iap2_bt_link_init(&p);
    p.application_message = bt_wireless_runtime_message;
    iap2_bt_auth_handle_message(&p, single, sizeof(single));
    assert(p.core.auth_failure == 0x1d03 && p.reject_count == 1 && p.reject_tags[0] == 17 &&
           !p.reject_invalid);
    iap2_bt_link_init(&p);
    p.application_message = bt_wireless_runtime_message;
    iap2_bt_auth_handle_message(&p, nested, sizeof(nested));
    assert(p.reject_count == 1 && p.reject_tags[0] == 24 && !p.reject_invalid);
    memcpy(bad, single, sizeof(bad));
    bad[7] = 5;
    iap2_bt_link_init(&p);
    p.application_message = bt_wireless_runtime_message;
    iap2_bt_auth_handle_message(&p, bad, sizeof(bad));
    assert(p.reject_invalid && !p.reject_count);
    /* Exercise header entry points so strict unused-function checks stay useful. */
    iap2_bt_link_feed(&p, NULL, 0);
    iap2_bt_auth_tick(&p);
    iap2_bt_auth_backend_result(&p, 0, NULL, 0);
    puts("Identification rejection: parameter IDs retained without payload, bounds enforced");
    return 0;
}
