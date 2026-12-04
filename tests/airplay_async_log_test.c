#include "../src/carplay_video_decoder/log.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <time.h>
#include <errno.h>
static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
int main(void) {
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        int p[2];
        assert(!pipe(p));
        int flags = fcntl(p[1], F_GETFL);
        assert(!fcntl(p[1], F_SETFL, flags | O_NONBLOCK));
        char fill[4096];
        memset(fill, 'x', sizeof(fill));
        while (write(p[1], fill, sizeof(fill)) > 0) {
        }
        assert(!fcntl(p[1], F_SETFL, flags));
        assert(!vp_log_start(p[1]));
        double start = seconds();
        for (unsigned i = 0; i < 10000; ++i)
            vp_log("blocked message %u\n", i);
        assert(seconds() - start < 1.0);
        assert(vp_log_dropped() > 0);
        start = seconds();
        vp_log_stop();
        assert(seconds() - start < 1.0);
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    FILE *file = tmpfile();
    assert(file);
    assert(!vp_log_start(fileno(file)));
    assert(fcntl(fileno(file), F_GETFL) & O_APPEND);
    errno = EFAULT;
    while (cp_log_module("APALT", "record=%u hex=%s", 1u, "012345") < 0) {
    }
    assert(errno == EFAULT);
    while (cp_log_puts("receiver-record") < 0) {
    }
    while (vp_log("ordered-first\n") < 0) {
    }
    while (vp_log("ordered-second\n") < 0) {
    }
    char big[5000];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = 0;
    assert(vp_log("%s", big) < 0);
    while (vp_log("after-overflow\n") < 0) {
    }
    vp_log_stop();
    rewind(file);
    char all[8192] = {0};
    assert(fread(all, 1, sizeof(all) - 1, file) > 0);
    char *a = strstr(all, "ordered-first\n"), *b = strstr(all, "ordered-second\n");
    assert(a && b && a < b);
    assert(strstr(all, "async-log dropped-total="));
    assert(strstr(all, "APALT record=1 hex=012345\n"));
    assert(strstr(all, "receiver-record\n"));
    assert(strstr(all, "queue-peak=") && strstr(all, "write-max-ms="));
    fclose(file);
    puts("Async log: blocked sink, bounded queue/shutdown, ordered drain and oversized-record "
         "accounting passed");
    return 0;
}
