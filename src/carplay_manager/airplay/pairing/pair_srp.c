#include "pair_srp.h"
#include "pair_srp_group.h"
#include "mbedtls/bignum.h"
#include "../../../../third_party/monocypher/monocypher-ed25519.h"
#include <string.h>
#define DO(x)                                                                                      \
    do {                                                                                           \
        if ((x) != 0)                                                                              \
            goto done;                                                                             \
    } while (0)
/* Hash concatenation uses explicit lengths; no C string terminator on wire. */
static void pair_srp_hash_parts(unsigned char out[64], const void *a, size_t an, const void *b,
                                size_t bn) {
    crypto_sha512_ctx ctx;
    crypto_sha512_init(&ctx);
    crypto_sha512_update(&ctx, a, an);
    crypto_sha512_update(&ctx, b, bn);
    crypto_sha512_final(&ctx, out);
}
void pair_srp_clear(struct pair_srp_session *s) {
    crypto_wipe(s, sizeof(*s));
    s->state = 255;
}
int pair_srp_start(struct pair_srp_session *s, const unsigned char rnd[48]) {
    mbedtls_mpi n, g, k, x, v, b, t, B;
    unsigned char buf[768], h[64];
    int ok = 0;
    mbedtls_mpi_init(&n);
    mbedtls_mpi_init(&g);
    mbedtls_mpi_init(&k);
    mbedtls_mpi_init(&x);
    mbedtls_mpi_init(&v);
    mbedtls_mpi_init(&b);
    mbedtls_mpi_init(&t);
    mbedtls_mpi_init(&B);
    if (s->state)
        goto done;
    DO(mbedtls_mpi_read_string(&n, 16, pair_srp_modulus_hex));
    DO(mbedtls_mpi_lset(&g, 5));
    DO(mbedtls_mpi_write_binary(&n, buf, 384));
    DO(mbedtls_mpi_write_binary(&g, buf + 384, 384));
    crypto_sha512(h, buf, 768);
    DO(mbedtls_mpi_read_binary(&k, h, 64));
    crypto_sha512(h, (const unsigned char *)"Pair-Setup:3939", 15);
    pair_srp_hash_parts(h, rnd, 16, h, 64);
    DO(mbedtls_mpi_read_binary(&x, h, 64));
    DO(mbedtls_mpi_exp_mod(&v, &g, &x, &n, NULL));
    DO(mbedtls_mpi_read_binary(&b, rnd + 16, 32));
    if (mbedtls_mpi_cmp_int(&b, 0) <= 0)
        goto done;
    DO(mbedtls_mpi_exp_mod(&t, &g, &b, &n, NULL));
    DO(mbedtls_mpi_mul_mpi(&B, &k, &v));
    DO(mbedtls_mpi_add_mpi(&B, &B, &t));
    DO(mbedtls_mpi_mod_mpi(&B, &B, &n));
    if (mbedtls_mpi_cmp_int(&B, 0) == 0)
        goto done;
    DO(mbedtls_mpi_write_binary(&B, s->public_key, 384));
    DO(mbedtls_mpi_write_binary(&v, s->verifier, 384));
    memcpy(s->secret, rnd + 16, 32);
    memcpy(s->salt, rnd, 16);
    s->state = 2;
    ok = 1;
done:
    mbedtls_mpi_free(&n);
    mbedtls_mpi_free(&g);
    mbedtls_mpi_free(&k);
    mbedtls_mpi_free(&x);
    mbedtls_mpi_free(&v);
    mbedtls_mpi_free(&b);
    mbedtls_mpi_free(&t);
    mbedtls_mpi_free(&B);
    crypto_wipe(buf, sizeof(buf));
    crypto_wipe(h, sizeof(h));
    if (!ok)
        pair_srp_clear(s);
    return ok;
}
int pair_srp_verify(struct pair_srp_session *s, const unsigned char a[384],
                    const unsigned char proof[64], unsigned char key[64],
                    unsigned char response[64]) {
    mbedtls_mpi n, A, v, b, u, t, S;
    unsigned char buf[384], h[64], hg[64], expected[64];
    crypto_sha512_ctx ctx;
    size_t len, i;
    int ok = 0;
    mbedtls_mpi_init(&n);
    mbedtls_mpi_init(&A);
    mbedtls_mpi_init(&v);
    mbedtls_mpi_init(&b);
    mbedtls_mpi_init(&u);
    mbedtls_mpi_init(&t);
    mbedtls_mpi_init(&S);
    if (s->state != 2)
        goto done;
    DO(mbedtls_mpi_read_string(&n, 16, pair_srp_modulus_hex));
    DO(mbedtls_mpi_read_binary(&A, a, 384));
    if (mbedtls_mpi_cmp_int(&A, 0) <= 0 || mbedtls_mpi_cmp_mpi(&A, &n) >= 0)
        goto done;
    pair_srp_hash_parts(h, a, 384, s->public_key, 384);
    DO(mbedtls_mpi_read_binary(&u, h, 64));
    if (mbedtls_mpi_cmp_int(&u, 0) == 0)
        goto done;
    DO(mbedtls_mpi_read_binary(&v, s->verifier, 384));
    DO(mbedtls_mpi_read_binary(&b, s->secret, 32));
    DO(mbedtls_mpi_exp_mod(&t, &v, &u, &n, NULL));
    DO(mbedtls_mpi_mul_mpi(&t, &A, &t));
    DO(mbedtls_mpi_mod_mpi(&t, &t, &n));
    if (mbedtls_mpi_cmp_int(&t, 0) == 0)
        goto done;
    DO(mbedtls_mpi_exp_mod(&S, &t, &b, &n, NULL));
    len = mbedtls_mpi_size(&S);
    if (!len || len > sizeof(buf))
        goto done;
    DO(mbedtls_mpi_write_binary(&S, buf, len));
    crypto_sha512(key, buf, len);
    DO(mbedtls_mpi_write_binary(&n, buf, 384));
    crypto_sha512(h, buf, 384);
    buf[0] = 5;
    crypto_sha512(hg, buf, 1);
    for (i = 0; i < 64; i++)
        h[i] ^= hg[i];
    crypto_sha512(hg, (const unsigned char *)"Pair-Setup", 10);
    crypto_sha512_init(&ctx);
    crypto_sha512_update(&ctx, h, 64);
    crypto_sha512_update(&ctx, hg, 64);
    crypto_sha512_update(&ctx, s->salt, 16);
    crypto_sha512_update(&ctx, a, 384);
    crypto_sha512_update(&ctx, s->public_key, 384);
    crypto_sha512_update(&ctx, key, 64);
    crypto_sha512_final(&ctx, expected);
    if (crypto_verify64(expected, proof))
        goto done;
    crypto_sha512_init(&ctx);
    crypto_sha512_update(&ctx, a, 384);
    crypto_sha512_update(&ctx, proof, 64);
    crypto_sha512_update(&ctx, key, 64);
    crypto_sha512_final(&ctx, response);
    ok = 1;
done:
    mbedtls_mpi_free(&n);
    mbedtls_mpi_free(&A);
    mbedtls_mpi_free(&v);
    mbedtls_mpi_free(&b);
    mbedtls_mpi_free(&u);
    mbedtls_mpi_free(&t);
    mbedtls_mpi_free(&S);
    pair_srp_clear(s);
    crypto_wipe(buf, sizeof(buf));
    crypto_wipe(h, sizeof(h));
    crypto_wipe(hg, sizeof(hg));
    crypto_wipe(expected, sizeof(expected));
    if (!ok) {
        crypto_wipe(key, 64);
        crypto_wipe(response, 64);
    }
    return ok;
}
