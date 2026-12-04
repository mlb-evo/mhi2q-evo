#include "../src/carplay_video_service/screen_aead.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
struct vector {
    unsigned char header[128], body[128];
    size_t n;
};
static struct vector read_vector(FILE *f) {
    struct vector v;
    assert(fread(v.header, 1, 128, f) == 128);
    v.n = v.header[0];
    assert(v.n < sizeof(v.body) && !v.header[1] && !v.header[2] && !v.header[3]);
    assert(fread(v.body, 1, v.n, f) == v.n);
    return v;
}
static int frame(VSScreenAEAD *s, struct vector *v, unsigned char *out, size_t cap, size_t *n) {
    return vs_screen_aead_decrypt_frame(s, 4, v->header, v->body, v->n, out, cap, n);
}
static void cleared(const VSScreenAEAD *s) {
    VSScreenAEAD zero;
    memset(&zero, 0, sizeof(zero));
    assert(!memcmp(s, &zero, sizeof(zero)));
}
int main(int argc, char **argv) {
    struct vector a, b, last, bad, changed;
    VSScreenAEAD s;
    unsigned char shared[32], out[128];
    size_t n;
    unsigned i;
    FILE *f;
    const unsigned char expected[] = {0, 0, 0, 3, 0x65, 1, 2, 0, 0, 0, 2, 0x41, 3};
    assert(argc == 2);
    f = fopen(argv[1], "rb");
    assert(f);
    a = read_vector(f);
    b = read_vector(f);
    last = read_vector(f);
    bad = read_vector(f);
    assert(fgetc(f) == EOF);
    fclose(f);
    for (i = 0; i < 32; i++)
        shared[i] = (unsigned char)i;
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    assert(frame(&s, &a, out, sizeof(out), &n) && n == sizeof(expected) &&
           !memcmp(out, expected, n));
    assert(s.counter == 1);
    assert(frame(&s, &b, out, sizeof(out), &n) && s.counter == 2);
    /* Replay is rejected and makes this key epoch unusable. */
    assert(!frame(&s, &b, out, sizeof(out), &n) && !n);
    cleared(&s);
    assert(!frame(&s, &a, out, sizeof(out), &n));
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    changed = a;
    changed.header[12] ^= 1;
    assert(!frame(&s, &changed, out, sizeof(out), &n));
    cleared(&s);
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    changed = a;
    changed.body[changed.n - 1] ^= 1;
    memset(out, 0xff, sizeof(out));
    assert(!frame(&s, &changed, out, sizeof(out), &n));
    for (i = 0; i < a.n - 16; i++)
        assert(out[i] == 0);
    cleared(&s);
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    assert(!frame(&s, &a, out, 1, &n));
    cleared(&s);
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    changed = a;
    changed.header[0]--;
    assert(!frame(&s, &changed, out, sizeof(out), &n));
    cleared(&s);
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    changed = a;
    changed.header[4] = 1;
    assert(!frame(&s, &changed, out, sizeof(out), &n));
    cleared(&s);
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    s.counter = UINT64_MAX;
    assert(frame(&s, &last, out, sizeof(out), &n) && s.exhausted);
    assert(!frame(&s, &a, out, sizeof(out), &n));
    cleared(&s);
    /* Valid AEAD but invalid NAL lengths must never reach a decoder. */
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX));
    assert(!frame(&s, &bad, out, sizeof(out), &n));
    cleared(&s);
    assert(vs_screen_aead_init(&s, shared, UINT64_MAX - 1));
    assert(!frame(&s, &a, out, sizeof(out), &n));
    cleared(&s);
    puts("Screen codec: independent AEAD vectors, length-prefixed NAL validation, "
         "replay/tamper/length/capacity/nonce exhaustion checks passed");
    return 0;
}
