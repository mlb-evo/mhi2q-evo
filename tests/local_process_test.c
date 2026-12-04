#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE 1
#include "../src/common/local_process.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--child")) {
        struct sockaddr_un address = {0};
        address.sun_family = AF_UNIX;
        assert(strlen(argv[2]) < sizeof(address.sun_path));
        strcpy(address.sun_path, argv[2]);
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(fd >= 0 && !connect(fd, (struct sockaddr *)&address, sizeof(address)));
        unsigned char done;
        assert(read(fd, &done, 1) == 1);
        close(fd);
        return 0;
    }
    struct cp_process_identity self, copy, peer;
    assert(cp_process_identity_read(getpid(), &self));
    assert(self.peer.pid == getpid() && self.peer.uid == geteuid() && self.birth);
    copy = self;
    assert(cp_process_identity_same(&self, &copy));
    ++copy.birth;
    assert(!cp_process_identity_same(&self, &copy));
    copy = self;
    ++copy.peer.uid;
    assert(!cp_process_identity_same(&self, &copy));
    copy = self;
    assert(!cp_process_identity_read(-1, &copy) && !memcmp(&copy, &self, sizeof(self)));
    char directory[] = "/tmp/local-process.XXXXXX";
    assert(mkdtemp(directory));
    struct sockaddr_un address = {0};
    address.sun_family = AF_UNIX;
    assert(snprintf(address.sun_path, sizeof(address.sun_path), "%s/socket", directory) > 0);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listener >= 0 && !bind(listener, (struct sockaddr *)&address, sizeof(address)) &&
           !listen(listener, 1));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(listener);
        /* Executable names/argv are outside the same-UID admission policy. */
        execl(argv[0], "/mnt/app/root/hooks/btstack", "--child", address.sun_path, (char *)NULL);
        _exit(127);
    }
    int fd = accept(listener, NULL, NULL);
    assert(fd >= 0);
    memset(&peer, 0x77, sizeof(peer));
    copy = peer;
    assert(!cp_local_peer_identity(fd, (uid_t)-1, &peer));
    assert(!memcmp(&peer, &copy, sizeof(peer)));
    const char *stage = "sentinel";
    assert(!cp_local_peer_identity_diagnostic(fd, geteuid() + 1, &peer, &stage) &&
           !strcmp(stage, "peer_identity_policy") && !memcmp(&peer, &copy, sizeof(peer)));
    assert(cp_local_peer_identity(fd, geteuid(), &peer) && peer.peer.pid == child);
    assert(peer.birth);
    assert(cp_local_peer_identity_diagnostic(fd, geteuid(), &peer, &stage) && !stage);
    assert(write(fd, "x", 1) == 1);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    copy = peer;
    assert(!cp_process_identity_read(child, &peer) && !memcmp(&copy, &peer, sizeof(peer)));
    close(fd);
    close(listener);
    assert(!unlink(address.sun_path) && !rmdir(directory));
    return 0;
}
