/* Bounded, standalone QNX platform diagnostic. No btstack/stock libraries,
 * persistent files, phone connections, or externally exposed listener. */
#define _POSIX_C_SOURCE 200112L
#include "../src/carplay_manager/wlan/crypto_selftest.h"
#include "../src/common/crypto/crypto_primitives.h"
#include "../src/carplay_manager/wlan/iap2_tunnel_rx.h"
#include "../src/common/iap2/iap2_tunnel_key.h"
#include "../src/carplay_manager/airplay/pairing/pair_verify.h"
#include "../third_party/monocypher/monocypher-ed25519.h"
#include "../third_party/monocypher/monocypher.h"
#include "crypto_test_vectors.h"
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void timeout_handler(int sig) {
    static const char msg[] = "INCOMPLETE: native deadline expired\n";
    (void)sig;
    (void)write(1, msg, sizeof(msg) - 1);
    _exit(124);
}
static int ready(int fd, int writing) {
    fd_set set;
    struct timeval tv;
    int rc;
    if (fd < 0 || fd >= FD_SETSIZE) {
        errno = EINVAL;
        return 0;
    }
    do {
        FD_ZERO(&set);
        FD_SET(fd, &set);
        tv.tv_sec = 3;
        tv.tv_usec = 0;
        rc = select(fd + 1, writing ? NULL : &set, writing ? &set : NULL, NULL, &tv);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0)
        errno = ETIMEDOUT;
    return rc > 0;
}
static int nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0;
}
static int read_random(const char *path, unsigned char out[64]) {
    size_t n = 0;
    ssize_t got;
    int saved, fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return 0;
    while (n < 64) {
        got = read(fd, out + n, 64 - n);
        if (got > 0) {
            n += (size_t)got;
            continue;
        }
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && ready(fd, 0))
            continue;
        if (got == 0)
            errno = EIO;
        saved = errno;
        close(fd);
        errno = saved;
        return 0;
    }
    close(fd);
    return 1;
}
static int random_test(unsigned char bytes[64]) {
    static const char *paths[] = {"/dev/urandom", "/dev/random"};
    unsigned char a[32], b[32], x[32], y[32], zero[32] = {0};
    unsigned i;
    int ok = 0;
    for (i = 0; i < 2; i++) {
        if (read_random(paths[i], bytes)) {
            printf("rng_device=%s read=64\n", paths[i]);
            break;
        }
        printf("rng_device=%s read_failed errno=%d\n", paths[i], errno);
    }
    if (i == 2)
        goto done;
    if (!memcmp(bytes, zero, 32) || !memcmp(bytes + 32, zero, 32) || !memcmp(bytes, bytes + 32, 32))
        goto done;
    crypto_x25519_public_key(a, bytes);
    crypto_x25519_public_key(b, bytes + 32);
    ok = crypto_x25519_shared_secret(x, bytes, b) &&
         crypto_x25519_shared_secret(y, bytes + 32, a) && !crypto_verify32(x, y);
done:
    crypto_wipe(x, sizeof(x));
    crypto_wipe(y, sizeof(y));
    printf("rng_read_and_x25519=%s (not an entropy-quality certification)\n", ok ? "PASS" : "FAIL");
    return ok;
}
/* Synthetic enrolled identities; fresh ephemeral keys from HU RNG. This
 * is a simulated controller within the process, never a phone pairing store. */
static int exchange(const unsigned char random[64], unsigned char read_key[32],
                    unsigned char frame[53]) {
    struct pair_verify_session s = {0};
    unsigned char seed[32], sk[64], pk[32], csk[64], cpk[32], peer[32], shared[32], enc[32];
    unsigned char m2[PAIR_VERIFY_SUB_MAX + 16], plain[PAIR_VERIFY_SUB_MAX], m3[94], sub[78],
        msg[74], controller_key[32];
    unsigned char nonce[12] = {0}, package[35] = {0};
    size_t n, i;
    int ok = 0;
    memcpy(seed, v_identity_seed, 32);
    crypto_ed25519_key_pair(sk, pk, seed);
    for (i = 0; i < 32; i++)
        seed[i] = (unsigned char)(i + 96);
    crypto_ed25519_key_pair(csk, cpk, seed);
    crypto_x25519_public_key(peer, random + 32);
    if (!pair_verify_start(&s, peer, random, sk, (const unsigned char *)"MMI-test", 8, m2, &n))
        goto done;
    if (!crypto_x25519_shared_secret(shared, random + 32, s.own))
        goto done;
    crypto_hkdf_sha512_32(shared, "Pair-Verify-Encrypt-Salt", "Pair-Verify-Encrypt-Info", enc);
    memcpy(nonce + 4, "PV-Msg02", 8);
    if (n != 92 || !crypto_chacha20poly1305_open(enc, nonce, NULL, 0, m2, n, plain))
        goto done;
    if (plain[0] != 1 || plain[1] != 8 || memcmp(plain + 2, "MMI-test", 8) || plain[10] != 10 ||
        plain[11] != 64)
        goto done;
    memcpy(msg, s.own, 32);
    memcpy(msg + 32, "MMI-test", 8);
    memcpy(msg + 40, peer, 32);
    if (crypto_ed25519_check(plain + 12, pk, msg, 72))
        goto done;
    memcpy(msg, peer, 32);
    memcpy(msg + 32, "phone-test", 10);
    memcpy(msg + 42, s.own, 32);
    sub[0] = 1;
    sub[1] = 10;
    memcpy(sub + 2, "phone-test", 10);
    sub[12] = 10;
    sub[13] = 64;
    crypto_ed25519_sign(sub + 14, csk, msg, 74);
    memcpy(nonce + 4, "PV-Msg03", 8);
    if (!crypto_chacha20poly1305_seal(enc, nonce, NULL, 0, sub, sizeof(sub), m3))
        goto done;
    if (!pair_verify_finish(&s, m3, sizeof(m3), (const unsigned char *)"phone-test", 10, cpk))
        goto done;
    if (!iap2_tunnel_derive_read_key(s.shared, UINT64_MAX, crypto_hmac_sha512, NULL, read_key) ||
        !iap2_tunnel_derive_read_key(shared, UINT64_MAX, crypto_hmac_sha512, NULL, controller_key))
        goto done;
    package[3] = 35;
    memcpy(package + 16, "comm", 4);
    memcpy(package + 32, "iap", 3);
    memset(nonce, 0, sizeof(nonce));
    frame[0] = 35;
    frame[1] = 0;
    ok = crypto_chacha20poly1305_seal(controller_key, nonce, frame, 2, package, sizeof(package),
                                      frame + 2);
done:
    pair_verify_clear(&s);
    crypto_wipe(sk, sizeof(sk));
    crypto_wipe(csk, sizeof(csk));
    crypto_wipe(shared, sizeof(shared));
    crypto_wipe(enc, sizeof(enc));
    crypto_wipe(controller_key, sizeof(controller_key));
    return ok;
}
struct receiver {
    unsigned count;
    unsigned char key[32];
};
static int open_frame(void *unused, const unsigned char nonce[12], const unsigned char aad[2],
                      const unsigned char *sealed, size_t n, unsigned char *plain) {
    struct receiver *s = unused;
    return crypto_chacha20poly1305_open(s->key, nonce, aad, 2, sealed, n, plain);
}
static int deliver(void *opaque, const unsigned char *p, size_t n) {
    struct receiver *s = opaque;
    if (n != 3 || memcmp(p, "iap", 3))
        return 0;
    s->count++;
    return 1;
}
static int socket_test(const unsigned char random[64]) {
    int listener = -1, client = -1, server = -1, ok = 0, error = 0;
    size_t sent = 0, received = 0;
    struct sockaddr_in addr;
    socklen_t len;
    ssize_t n;
    unsigned char buf[7];
    struct iap2_tunnel_rx *rx = NULL;
    struct receiver sink = {0};
    unsigned char frame[53];
    const char *stage = "fresh_pair_verify";
    if (!exchange(random, sink.key, frame))
        goto done;
    stage = "allocate";
    rx = malloc(sizeof(*rx));
    if (!rx)
        goto done;
    if (!iap2_tunnel_init(rx, open_frame, deliver, &sink))
        goto done;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(UINT32_C(0x7f000001));
    stage = "listen";
    listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0 || !nonblock(listener) ||
        bind(listener, (struct sockaddr *)&addr, sizeof(addr)) || listen(listener, 1))
        goto done;
    len = sizeof(addr);
    if (getsockname(listener, (struct sockaddr *)&addr, &len))
        goto done;
    stage = "connect";
    client = socket(AF_INET, SOCK_STREAM, 0);
    if (client < 0 || !nonblock(client))
        goto done;
    if (connect(client, (struct sockaddr *)&addr, sizeof(addr)) && errno != EINPROGRESS)
        goto done;
    if (!ready(client, 1))
        goto done;
    len = sizeof(error);
    if (getsockopt(client, SOL_SOCKET, SO_ERROR, &error, &len))
        goto done;
    if (error) {
        errno = error;
        goto done;
    }
    stage = "accept";
    if (!ready(listener, 0))
        goto done;
    server = accept(listener, NULL, NULL);
    if (server < 0 || !nonblock(server))
        goto done;
    stage = "send";
    while (sent < sizeof(frame)) {
        if (!ready(client, 1))
            goto done;
        n = send(client, frame + sent, sizeof(frame) - sent, 0);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (n <= 0)
            goto done;
        sent += (size_t)n;
    }
    if (shutdown(client, SHUT_WR))
        goto done;
    stage = "receive";
    for (;;) {
        if (!ready(server, 0))
            goto done;
        n = recv(server, buf, sizeof(buf), 0);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (n < 0)
            goto done;
        if (!n)
            break;
        received += (size_t)n;
        if (received > sizeof(frame) || !iap2_tunnel_feed(rx, buf, (size_t)n))
            goto done;
    }
    stage = "finish";
    ok = iap2_tunnel_finish(rx) && sink.count == 1 && received == sizeof(frame);
done:
    error = errno;
    if (server >= 0)
        close(server);
    if (client >= 0)
        close(client);
    if (listener >= 0)
        close(listener);
    if (rx) {
        iap2_tunnel_clear(rx);
        free(rx);
    }
    printf("loopback_aead_type130=%s stage=%s errno=%d bytes=%lu delivered=%u\n",
           ok ? "PASS" : "FAIL", stage, ok ? 0 : error, (unsigned long)received, sink.count);
    crypto_wipe(sink.key, sizeof(sink.key));
    return ok;
}
int main(void) {
    int crypto_ok, rng_ok, socket_ok = 0;
    unsigned char random[64] = {0};
    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGALRM, timeout_handler);
    signal(SIGPIPE, SIG_IGN);
    alarm(90);
    puts("wireless_platform_probe_v1; synthetic identities only; loopback only");
    crypto_ok = crypto_selftest();
    printf("crypto_pair_verify_and_type130=%s line=%d\n", crypto_ok ? "FAIL" : "PASS", crypto_ok);
    rng_ok = random_test(random);
    if (!crypto_ok && rng_ok)
        socket_ok = socket_test(random);
    else
        puts("loopback_aead_type130=SKIP prerequisites failed");
    crypto_wipe(random, sizeof(random));
    alarm(0);
    puts(!crypto_ok && rng_ok && socket_ok ? "COMPLETE" : "INCOMPLETE");
    puts("No iPhone pairing, Wi-Fi advertisement, MFi, or CarPlay session attempted.");
    return crypto_ok || !rng_ok || !socket_ok;
}
