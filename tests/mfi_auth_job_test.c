#define _POSIX_C_SOURCE 200809L
#include "../src/common/mfi/mfi_auth_job.h"
#include <assert.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static void pause_ms(void) {
    struct timespec t = {0, 1000000};
    nanosleep(&t, NULL);
}
static int finish(struct mfi_auth_job *j, uint64_t now) {
    int rc = 0;
    unsigned i;
    for (i = 0; i < 3000 && !rc; i++) {
        rc = mfi_auth_job_poll(j, now + i);
        pause_ms();
    }
    assert(rc && !j->pid);
    return rc;
}
int main(int argc, char **argv) {
    struct mfi_auth_job j;
    unsigned char challenge[20] = {0};
    if (argc == 2) {
        assert(!strcmp(argv[1], "certificate") ||
               !strcmp(argv[1], "0000000000000000000000000000000000000000"));
        if (strstr(argv[0], "slow")) {
            close(1);
            for (;;)
                pause();
        }
        if (strstr(argv[0], "bad")) {
            assert(write(1, "invalid", 7) == 7);
            return 0;
        }
        assert(write(1, "MFI1\0\0\0\2ab", 10) == 10);
        return 0;
    }
    assert(argc == 4);
    assert(mfi_auth_job_start(&j, argv[1], 1, challenge, 0));
    assert(fcntl(j.fd, F_GETFL) & O_NONBLOCK);
    assert(finish(&j, 0) == 1 && j.used == 10 && j.child_started && !strcmp(j.stage, "complete"));
    mfi_auth_job_clear(&j);
    assert(mfi_auth_job_start(&j, argv[1], 2, challenge, 0));
    assert(finish(&j, 0) == 1);
    mfi_auth_job_clear(&j);
    assert(mfi_auth_job_start(&j, argv[2], 1, challenge, 0));
    assert(finish(&j, 0) == -1 && j.error == EPROTO && !strcmp(j.stage, "output_frame"));
    mfi_auth_job_clear(&j);
    assert(mfi_auth_job_start(&j, argv[3], 1, challenge, 0));
    assert(mfi_auth_job_poll(&j, 0) == 0);
    mfi_auth_job_cancel(&j);
    assert(finish(&j, 1) == -1);
    mfi_auth_job_clear(&j);
    assert(mfi_auth_job_start(&j, argv[3], 1, challenge, 0));
    {
        unsigned i;
        for (i = 0; i < 3000 && j.fd >= 0; i++) {
            assert(mfi_auth_job_poll(&j, i) == 0);
            pause_ms();
        }
        assert(j.fd < 0 && j.pid > 0);
    }
    assert(finish(&j, 37001) == -1 && j.error == ETIMEDOUT && !strcmp(j.stage, "deadline"));
    mfi_auth_job_clear(&j);
    assert(!mfi_auth_job_start(&j, "/nonexistent/helper", 1, challenge, 0) && !j.pid &&
           !j.child_started && j.error == ENOENT && !strcmp(j.stage, "posix_spawn"));
    mfi_auth_job_clear(&j);
    puts("Network MFi job: actual child, framed result, invalid output, cancellation/reap, timeout "
         "and spawn failure passed");
    return 0;
}
