#include "../src/hook_smartphone_integrator/p5092_md5.h"
#include <assert.h>
#include <string.h>

/* ABI forwarding/lifetime mock. The separate ARM oracle executes the actual
 * saved libutil algorithm and verifies these digest bytes independently. */
static unsigned constructed, updated, destroyed, bad_digest;
static const unsigned char serial[] = "A-bC012";
static unsigned char golden[SI_MD5_DIGEST_BYTES] = {0x7b, 0xbd, 0x5e, 0x39, 0x5f, 0x6b, 0x8f, 0x44,
                                                    0xbf, 0xa4, 0xb7, 0x17, 0x80, 0x61, 0xfd, 0x53};
static struct si_md5_digest digest = {SI_MD5_DIGEST_BYTES, golden, SI_MD5_DIGEST_BYTES};
static void construct(void *engine) {
    memset(engine, 0x55, SI_MD5_ENGINE_WORDS * sizeof(uint32_t));
    constructed++;
}
static void destroy(void *engine) {
    assert(((unsigned char *)engine)[0] == 0x55);
    destroyed++;
}
static void update(void *engine, const void *raw, unsigned size) {
    (void)engine;
    assert(size == sizeof(serial) - 1 && !memcmp(raw, serial, size));
    updated++;
}
static const struct si_md5_digest *get_digest(void *engine) {
    (void)engine;
    return bad_digest ? NULL : &digest;
}
int main(void) {
    struct si_md5_api api = {construct, destroy, update, get_digest};
    char address[SI_MD5_ADDRESS_BYTES + 1];
    memset(address, 'x', sizeof(address));
    assert(si_md5_address(&api, serial, sizeof(serial) - 1, address));
    assert(!strcmp(address, "7bbd5e395f6b8f44bfa4b7178061fd53"));
    assert(constructed == 1 && updated == 1 && destroyed == 1);
    memset(address, 'x', sizeof(address));
    bad_digest = 1;
    assert(!si_md5_address(&api, serial, sizeof(serial) - 1, address));
    assert(constructed == 2 && updated == 2 && destroyed == 2 && address[0] == 'x');
    assert(!si_md5_address(&api, serial, sizeof(serial), address)); /* iAP2 NUL */
    assert(!si_md5_address(&api, serial, 0, address));
    assert(!si_md5_address(&api, serial, SI_MD5_SERIAL_MAX_BYTES + 1, address));
    assert(constructed == 2 && updated == 2 && destroyed == 2 && address[0] == 'x');
    return 0;
}
