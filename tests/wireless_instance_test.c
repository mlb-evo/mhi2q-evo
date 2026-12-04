#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/wlan/instance.h"
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
int main(void) {
    char directory[] = "/tmp/wr-instance-XXXXXX", path[512], alias[512], text[32] = {0};
    const char original[] = "legacy marker\n";
    assert(mkdtemp(directory));
    assert(snprintf(path, sizeof(path), "%s/wcp-receiver.lock", directory) > 0);
    assert(snprintf(alias, sizeof(alias), "%s/alias", directory) > 0);
    int file = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(file >= 0 && write(file, original, sizeof(original)) == sizeof(original));
    assert(!close(file));
    int pipefd[2];
    assert(!pipe(pipefd));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        struct wr_instance held;
        close(pipefd[0]);
        wr_instance_init(&held);
        assert(wr_instance_acquire(&held, path));
        assert(fcntl(held.fd, F_GETFD) & FD_CLOEXEC);
        assert(write(pipefd[1], "R", 1) == 1);
        for (;;) {
            pause();
        }
    }
    close(pipefd[1]);
    char ready;
    assert(read(pipefd[0], &ready, 1) == 1 && ready == 'R');
    close(pipefd[0]);
    struct wr_instance next;
    wr_instance_init(&next);
    assert(!wr_instance_acquire(&next, path) && (errno == EACCES || errno == EAGAIN));
    assert(!kill(child, SIGKILL));
    int status;
    assert(waitpid(child, &status, 0) == child && WIFSIGNALED(status));
    assert(wr_instance_acquire(&next, path));
    assert(!wr_instance_acquire(&next, path) && errno == EALREADY);
    assert(wr_instance_release(&next) && wr_instance_release(&next));
    assert(wr_instance_acquire(&next, path) && wr_instance_release(&next));
    file = open(path, O_RDONLY);
    assert(file >= 0 && read(file, text, sizeof(text)) == sizeof(original));
    assert(!memcmp(text, original, sizeof(original)) && !close(file));
    assert(!symlink(path, alias));
    assert(!wr_instance_acquire(&next, alias) && errno == EPERM);
    assert(!unlink(alias) && !link(path, alias));
    assert(!wr_instance_acquire(&next, path) && errno == EPERM);
    assert(!unlink(alias) && !chmod(path, 0644));
    assert(!wr_instance_acquire(&next, path) && errno == EPERM);
    assert(!unlink(path) && !rmdir(directory));
    puts("Receiver instance: live-owner exclusion, SIGKILL/restart, preserved stale bytes, "
         "symlink/hard-link/mode refusal PASS");
    return 0;
}
