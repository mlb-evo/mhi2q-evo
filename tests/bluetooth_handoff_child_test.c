/* Managed SI keeps its log on stderr; stdout may point to /dev/null. */
#define _POSIX_C_SOURCE 200809L
#include "../src/carplay_manager/wlan/bluetooth_handoff_child.h"
#include "../src/common/async_log.h"
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc == 3) {
        assert(!cp_log_start(STDOUT_FILENO, "fixture"));
        cp_log_puts("handoff_fixture=started");
        cp_log_stop();
        return 0;
    }
    assert(argc == 1 && argv[0][0] == '/');
    char config[] = "/tmp/handoff-config.XXXXXX", log[] = "/tmp/handoff-log.XXXXXX";
    int config_fd = mkstemp(config), log_fd = mkstemp(log);
    assert(config_fd >= 0 && log_fd >= 0);
    close(config_fd);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        int null_fd = open("/dev/null", O_WRONLY);
        assert(null_fd >= 0 && dup2(null_fd, STDOUT_FILENO) >= 0);
        assert(dup2(log_fd, STDERR_FILENO) >= 0);
        close(null_fd);
        close(log_fd);
        assert(!cp_log_start(STDERR_FILENO, "manager"));
        struct bt_handoff_child child;
        bt_handoff_child_init(&child);
        assert(bt_handoff_child_start(&child, argv[0], config, "02:00:00:00:00:03"));
        for (unsigned i = 0; child.pid && i < 500; ++i) {
            struct timespec delay = {0, 10000000};
            bt_handoff_child_poll(&child, i * 10);
            if (child.pid) {
                nanosleep(&delay, NULL);
            }
        }
        assert(!child.pid && child.input == -1);
        cp_log_stop();
        _exit(0);
    }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(lseek(log_fd, 0, SEEK_SET) == 0);
    char text[4096];
    ssize_t size = read(log_fd, text, sizeof(text) - 1);
    assert(size > 0);
    text[size] = 0;
    assert(strstr(text, "bluetooth_handoff=requested action=child_started"));
    assert(strstr(text, "bluetooth_handoff=child_exit code=0 signal=0"));
    assert(strstr(text, "handoff_fixture=started"));
    close(log_fd);
    assert(!unlink(config) && !unlink(log));
    return 0;
}
