#include "../src/hook_smartphone_integrator/native_strings.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

static const unsigned char serial[] = {'A', '-', 0xc3, 0x84, 0xe5, 0xad, 0x97};
static unsigned constructed, destroyed, fetched, assigned, null_bytes;
static uint32_t reported_size = sizeof(serial);
static void *current;
static void utf8(void *result, const void *source) {
    assert(source == serial);
    memset(result, 0x55, SI_NATIVE_STRING_BYTES);
    memcpy((unsigned char *)result + SI_NATIVE_STRING_BYTE_COUNT_OFFSET, &reported_size,
           sizeof(reported_size));
    current = result;
    constructed++;
}
static const unsigned char *bytes(const void *string, unsigned offset) {
    assert(string == current && offset == 0);
    fetched++;
    return null_bytes ? NULL : serial;
}
static void destroy(void *string) {
    assert(string == current);
    current = NULL;
    destroyed++;
}
static void set(void *string, const char *address, unsigned encoding, unsigned count,
                unsigned copy) {
    assert(string == serial && !strcmp(address, "7bbd5e395f6b8f44bfa4b7178061fd53"));
    /* Literal vector from actual stock hash assignment ABI. */
    assert(encoding == 2 && count == 0 && copy == 0);
    assigned++;
}
int main(void) {
    struct si_native_string_api api = {utf8, bytes, destroy, set};
    unsigned char output[sizeof(serial) + 1];
    size_t size = 1234;
    memset(output, 0xaa, sizeof(output));
    assert(si_native_string_utf8_copy(&api, serial, output, sizeof(serial), &size));
    assert(size == sizeof(serial) && !memcmp(serial, output, size) && output[size] == 0xaa);
    assert(constructed == 1 && destroyed == 1 && fetched == 1);
    memset(output, 0xaa, sizeof(output));
    size = 1234;
    assert(!si_native_string_utf8_copy(&api, serial, output, sizeof(serial) - 1, &size));
    assert(size == 1234 && output[0] == 0xaa && fetched == 1);
    null_bytes = 1;
    assert(!si_native_string_utf8_copy(&api, serial, output, sizeof(output), &size));
    assert(size == 1234 && output[0] == 0xaa && constructed == destroyed);
    reported_size = 0;
    assert(si_native_string_utf8_copy(&api, serial, output, sizeof(output), &size) && size == 0);
    assert(output[0] == 0xaa && constructed == destroyed);
    assert(si_native_string_address(&api, (void *)serial, "7bbd5e395f6b8f44bfa4b7178061fd53"));
    assert(!si_native_string_address(&api, (void *)serial, "7BBD5E395F6B8F44BFA4B7178061FD53"));
    assert(!si_native_string_address(&api, (void *)serial, "short"));
    assert(!si_native_string_address(&api, (void *)serial, "7bbd5e395f6b8f44bfa4b7178061fd53X"));
    assert(assigned == 1);
    return 0;
}
