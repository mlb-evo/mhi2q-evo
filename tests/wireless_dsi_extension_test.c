#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/dsicarplay/dsicarplay_internal.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#ifdef WD_TEST_FCNTL_SHIM
void wd_test_fcntl_failure(unsigned);
int wd_test_fcntl_failed_fd(void);
#endif
struct fixture {
    unsigned attach, withdraw, finish, step;
    int fail_attach, fail_finish;
};
static int attach(void *context, void *agent) {
    struct fixture *f = context;
    assert(agent == f && !f->step);
    f->step = 1;
    ++f->attach;
    return !f->fail_attach;
}
static void withdraw(void *context) {
    struct fixture *f = context;
    assert(f->step == 1);
    f->step = 2;
    ++f->withdraw;
}
static int finish(void *context) {
    struct fixture *f = context;
    assert(f->step == 2);
    f->step = 3;
    ++f->finish;
    return !f->fail_finish;
}
int main(void) {
    assert(!cp_log_start(STDERR_FILENO, "dsi-extension-test"));
#ifdef WD_TEST_FCNTL_SHIM
    for (unsigned index = 1; index <= 4; ++index) {
        wd_test_fcntl_failure(index);
        assert(!dsicarplay_start_extended(NULL, 1, NULL));
        int fd = wd_test_fcntl_failed_fd();
        assert(fd >= 0 && fcntl(fd, F_GETFD) < 0 && errno == EBADF);
    }
    wd_test_fcntl_failure(0);
#endif
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        struct fixture f = {0};
        struct dsicarplay_extension extension = {attach, withdraw, finish, &f, NULL};
        /* An extension cannot get a synthetic native Agent through host mode. */
        assert(!dsicarplay_start_extended(NULL, 1, &extension));
        struct dsicarplay_provider *d = dsicarplay_start_extended(NULL, 1, NULL);
        assert(d);
        for (unsigned i = 0; i < 2; ++i) {
            assert(fcntl(d->wake[i], F_GETFL) & O_NONBLOCK);
            assert(fcntl(d->wake[i], F_GETFD) & FD_CLOEXEC);
        }
        /* Inject coordinator boundaries only; no native readiness claim. */
        d->extension = extension;
        assert(!dsicarplay_extension_attach(d, &f) && !f.attach);
        d->native_started = 1;
        assert(!dsicarplay_extension_attach(d, NULL) && !f.attach);
        d->stopping = 1;
        assert(!dsicarplay_extension_attach(d, &f) && !f.attach);
        d->stopping = 0;
        f.fail_attach = scenario == 1;
        f.fail_finish = scenario == 2;
        assert(dsicarplay_extension_attach(d, &f) == !f.fail_attach);
        assert(!dsicarplay_extension_attach(d, &f) && f.attach == 1);
        if (scenario == 3) {
            /* Finish without withdrawal is terminal retention, not disposal. */
            assert(!dsicarplay_extension_finish(d) && d->retain_native && !f.finish);
        }
        dsicarplay_extension_withdraw(d);
        dsicarplay_extension_withdraw(d);
        assert(f.withdraw == 1);
        int ok = dsicarplay_extension_finish(d);
        assert(ok == (scenario != 2 && scenario != 3));
        assert(dsicarplay_extension_finish(d) == ok);
        assert(f.finish == (scenario == 3 ? 0u : 1u));
        assert(d->retain_native == (unsigned)!ok);
        if (!ok) {
            /* Prove stop retains the entire live dependency graph. Test then
             * disposes model storage manually, outside production lifecycle. */
            dsicarplay_close(d);
            assert(fcntl(d->wake[0], F_GETFD) >= 0);
            d->retain_native = 0;
        }
        dsicarplay_close(d);
    }
    cp_log_stop();
    return 0;
}
