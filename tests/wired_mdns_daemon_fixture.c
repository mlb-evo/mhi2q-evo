#define _POSIX_C_SOURCE 200809L
#include "wired_mdns_daemon_fixture.h"
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>
int main(int argc, char **argv) {
    assert(argc == 2 && !strcmp(argv[1], "-f"));
    assert(fcntl(42, F_GETFD) < 0);
    assert(fcntl(43, F_GETFD) < 0);
    if (!access(WIRED_MDNS_RUNTIME "/ignore-term", F_OK)) {
        assert(signal(SIGTERM, SIG_IGN) != SIG_ERR);
    }
    int ready = open(WIRED_MDNS_RUNTIME "/ready", O_CREAT | O_WRONLY | O_EXCL, 0600);
    assert(ready >= 0);
    close(ready);
    for (;;) {
        pause();
    }
}
