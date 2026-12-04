/* Actual helper entry and request loop with a synthetic backend, not stock MFi. */
#define main mss_helper_entry
#include "../src/mfi_sap_session_helper/mfi_sap_session_helper.c"
#undef main
#include <assert.h>
#include <time.h>
struct fake_sap {
    unsigned exchanged, decrypts;
};
static const char *fixture_name;
static int fake_exchange(void *sap, const void *p, size_t n, unsigned char **out, size_t *size,
                         unsigned char *done) {
    struct fake_sap *s = sap;
    assert(!s->exchanged && n == MFI_SAP_REQUEST_SIZE && ((const unsigned char *)p)[0] == 1);
    cp_log_puts("fake_sap=exchange");
    if (strstr(fixture_name, "slow") || strstr(fixture_name, "ignoreterm")) {
        kill(getppid(), SIGUSR1); /* Test-only deterministic barrier before cancellation. */
        while (!stopped || strstr(fixture_name, "ignoreterm")) {
            struct timespec pause = {0, 10000000L};
            nanosleep(&pause, NULL);
        }
        return -1;
    }
    if (strstr(fixture_name, "exchangefail"))
        return -1;
    *size = strstr(fixture_name, "max") ? MFI_SAP_RESPONSE_MAX : MFI_SAP_RESPONSE_MIN;
    *out = malloc(*size);
    assert(*out);
    memset(*out, 'R', *size);
    *done = 1;
    s->exchanged = 1;
    return 0;
}
static int fake_decrypt(void *sap, const void *p, size_t n, void *out) {
    struct fake_sap *s = sap;
    assert(s->exchanged && n == MSS_KEY_BYTES);
    cp_log_printf("fake_sap=decrypt number=%u\n", ++s->decrypts);
    if (strstr(fixture_name, "keyhold")) {
        memset(out, 0x55, n);
        kill(getppid(), SIGUSR1);
        while (!stopped) {
            struct timespec pause = {0, 10000000L};
            nanosleep(&pause, NULL);
        }
        return -1;
    }
    if (strstr(fixture_name, "decryptfail")) {
        memset(out, 0x55, n);
        return -1;
    }
    for (size_t i = 0; i < n; ++i)
        ((unsigned char *)out)[i] = ((const unsigned char *)p)[i] ^ (0xa4 + s->decrypts);
    return 0;
}
int mss_backend_open(struct mss_backend *b) {
    assert(!getenv("LD_PRELOAD") && !getenv("MSS_TEST_LEAK"));
    assert(fcntl(99, F_GETFD) < 0 && errno == EBADF);
    memset(b, 0, sizeof(*b));
    if (strstr(fixture_name, "openfail"))
        return 0;
    if (strstr(fixture_name, "ignoreterm"))
        signal(SIGTERM, SIG_IGN);
    b->sap = calloc(1, sizeof(struct fake_sap));
    assert(b->sap);
    b->exchange = fake_exchange;
    b->decrypt = fake_decrypt;
    cp_log_puts("fake_sap=create");
    return 1;
}
void mss_backend_close(struct mss_backend *b) {
    if (b->sap) {
        cp_log_puts("fake_sap=delete");
        mss_wipe(b->sap, sizeof(struct fake_sap));
        free(b->sap);
    }
    memset(b, 0, sizeof(*b));
}
int main(int argc, char **argv) {
    fixture_name = argv[0];
    return mss_helper_entry(argc, argv);
}
