#include "../src/common/carplay_usb_target.h"
#include "../src/common/carplay_name_target.h"
#include <assert.h>
#include <string.h>

int main(void) {
    static const char token[] = "0123456789abcdef0123456789abcdef";
    /* Independent literal vector: exact mixed case/punctuation and non-ASCII
     * bytes, without the terminating zero from the iAP2 string TLV. */
    static const unsigned char original[] = "A-bC012\xc3\xa9";
    unsigned char literal[] = "0123456789abcdef0123456789abcdef\n412d6243303132c3a9\n";
    unsigned char output[WCU_ID_MAX_BYTES], encoded[WCU_RECORD_MAX_BYTES];
    size_t n = 0, size = sizeof(literal) - 1;
    {
        const unsigned char name_literal[] = "0123456789abcdef0123456789abcdef\n50686f6ec3a9\n";
        const unsigned char empty_literal[] = "0123456789abcdef0123456789abcdef\n\n";
        unsigned char long_name[WCN_NAME_MAX_BYTES];
        assert(
            wcn_decode(token, name_literal, sizeof(name_literal) - 1, output, sizeof(output), &n));
        assert(n == 6 && !memcmp(output, "Phon\xc3\xa9", n));
        assert(wcn_encode(token, output, n, encoded, sizeof(encoded)) == sizeof(name_literal) - 1);
        assert(!memcmp(encoded, name_literal, sizeof(name_literal) - 1));
        assert(wcn_decode(token, empty_literal, sizeof(empty_literal) - 1, output, sizeof(output),
                          &n) &&
               !n);
        assert(wcn_encode(token, output, 0, encoded, sizeof(encoded)) == sizeof(empty_literal) - 1);
        assert(!memcmp(encoded, empty_literal, sizeof(empty_literal) - 1));
        assert(!wcn_decode("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", name_literal,
                           sizeof(name_literal) - 1, output, sizeof(output), &n));
        assert(!wcn_encode(token, (const unsigned char *)"\xff", 1, encoded, sizeof(encoded)));
        memset(long_name, 'A', sizeof(long_name));
        size_t bytes = wcn_encode(token, long_name, sizeof(long_name), encoded, sizeof(encoded));
        assert(bytes && wcn_decode(token, encoded, bytes, output, sizeof(output), &n));
        assert(n == sizeof(long_name) && !memcmp(output, long_name, n));
    }
    assert(wcu_decode(token, literal, size, output, sizeof(output), &n));
    assert(n == sizeof(original) - 1 && !memcmp(output, original, n));
    assert(wcu_encode(token, original, n, encoded, sizeof(encoded)) == size);
    assert(!memcmp(encoded, literal, size));
    memset(output, 0x55, sizeof(output));
    n = 99;
    literal[0] = 'x';
    assert(!wcu_decode(token, literal, size, output, sizeof(output), &n));
    assert(output[0] == 0x55 && n == 99);
    literal[0] = token[0];
    assert(!wcu_decode(token, literal, size - 1, output, sizeof(output), &n));
    assert(!wcu_decode(token, literal, size, output, 1, &n));
    literal[WCU_PREFIX_BYTES] = 'g';
    assert(!wcu_decode(token, literal, size, output, sizeof(output), &n));
    literal[WCU_PREFIX_BYTES] = '0';
    literal[WCU_PREFIX_BYTES + 1] = '0';
    assert(!wcu_decode(token, literal, size, output, sizeof(output), &n));
    return 0;
}
