#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/common/local_peer.h"
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
int main(void) {
    char directory[] = "/tmp/local-peer.XXXXXX";
    struct sockaddr_un address;
    assert(mkdtemp(directory));
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    assert(snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory) > 0);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)) &&
           !chmod(address.sun_path, 0600) && !listen(listener, 1));
    pid_t parent = getpid(), child = fork();
    assert(child >= 0);
    if (!child) {
        close(listener);
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
        struct cp_local_peer peer;
        assert(cp_local_peer_read(fd, &peer) && peer.pid == parent && peer.uid == geteuid());
        assert(cp_local_peer_matches(fd, parent, geteuid()));
        const unsigned char claimed_pid[] = {0, 0, 0, 1};
        assert(write(fd, claimed_pid, sizeof(claimed_pid)) == sizeof(claimed_pid));
        unsigned char done;
        assert(read(fd, &done, 1) == 1);
        close(fd);
        _exit(0);
    }
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    struct cp_local_peer peer = {7, 8, 9};
    unsigned char claim[4];
    assert(read(fd, claim, sizeof(claim)) == sizeof(claim));
    assert(cp_local_peer_read(fd, &peer) && peer.pid == child && peer.uid == geteuid());
    assert(cp_local_peer_matches(fd, child, geteuid()));
    assert(!cp_local_peer_matches(fd, parent, geteuid()) && errno == EACCES);
    assert(!cp_local_peer_matches(fd, child, (uid_t)-1) && errno == EACCES);
    const char *stage = "sentinel";
    assert(cp_local_peer_read_diagnostic(fd, &peer, &stage) && !stage);
    struct cp_local_peer before = peer;
    assert(!cp_local_peer_read(-1, &peer) && !memcmp(&peer, &before, sizeof(peer)));
    assert(!cp_local_peer_read(fd, NULL) && errno == EINVAL);
    assert(!cp_local_peer_read_diagnostic(fd, NULL, &stage) && errno == EINVAL &&
           !strcmp(stage, "peer_arguments"));
    assert(!cp_local_peer_read_diagnostic(-1, &peer, &stage) &&
           !strcmp(stage, "peer_socket_option") && !memcmp(&peer, &before, sizeof(peer)));
    assert(write(fd, "x", 1) == 1);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    close(fd);
    close(listener);
    assert(!unlink(address.sun_path) && !rmdir(directory));
    return 0;
}
