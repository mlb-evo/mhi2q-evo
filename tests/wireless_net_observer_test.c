#define main observer_main
#include "../src/wireless_net_observer/wireless_net_observer.c"
#undef main
#include <assert.h>
int main(void) {
    FILE *log = tmpfile();
    int saved = dup(1);
    char out[20000];
    size_t n;
    uint64_t start;
    assert(log && saved >= 0);
    fflush(stdout);
    assert(dup2(fileno(log), 1) >= 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    query("success", "echo fixture", now() + 3000);
    start = now();
    query("timeout", "exec sleep 10", now() + 3000);
    assert(now() - start < 4000);
    query("missing", "exec /not/a/utility", now() + 3000);
    query("bounded", "while :; do echo abcdefghijklmnopqrstuvwxyz; done", now() + 3000);
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    rewind(log);
    n = fread(out, 1, sizeof(out) - 1, log);
    out[n] = 0;
    fclose(log);
    assert(strstr(out, "fixture") && strstr(out, "query_result=complete"));
    assert(strstr(out, "query_result=timeout_or_interrupted") &&
           strstr(out, "query_result=truncated"));
    {
        pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            signal(SIGINT, SIG_DFL);
            for (;;)
                pause();
        }
        capture_stop(child);
    }
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    puts("AP observer: bounded output, command timeout, missing utility and child reaping passed");
    return 0;
}
