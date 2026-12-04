/* Read-only dmdt adapter. A PTY preserves line-buffered output when dmdt
 * terminates with _Exit without flushing stdout (a pipe/file can stay empty).
 * No graphics, preload shim or DisplayManager mutation. */
#ifndef __QNXNTO__
#define _XOPEN_SOURCE 600
#endif
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef DMDT_PATH
#define DMDT_PATH "/eso/bin/apps/dmdt"
#endif
#ifndef CAPTURE_TIMEOUT_SECONDS
#define CAPTURE_TIMEOUT_SECONDS 5
#endif
#define OUTPUT_LIMIT (256u * 1024u)

static volatile sig_atomic_t interrupted;
static void interrupt_capture(int sig) {
    interrupted = sig;
}

static double monotonic_seconds(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0)
        return -1;
    return (double)t.tv_sec + (double)t.tv_nsec / 1000000000.0;
}

int main(int argc, char **argv) {
    int master = -1, slave = -1, status = 0, result = 1;
    int child_done = 0, output_done = 0;
    pid_t child = -1;
    char *name, buffer[4096];
    size_t total = 0;
    double start, now;
    struct sigaction action;

    if (argc != 2 || (strcmp(argv[1], "gd") && strcmp(argv[1], "gs"))) {
        fprintf(stderr, "usage: dmdt_capture gd|gs (read only)\n");
        return 2;
    }
    memset(&action, 0, sizeof(action));
    action.sa_handler = interrupt_capture;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) || sigaction(SIGTERM, &action, NULL) ||
        sigaction(SIGHUP, &action, NULL)) {
        perror("dmdt_capture: sigaction");
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    start = monotonic_seconds();
    if (start < 0) {
        perror("dmdt_capture: clock_gettime");
        return 1;
    }
    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) || unlockpt(master)) {
        perror("dmdt_capture: open/grant/unlock PTY");
        goto cleanup;
    }
    name = ptsname(master);
    if (!name || (slave = open(name, O_RDWR | O_NOCTTY)) < 0) {
        perror("dmdt_capture: open PTY slave");
        goto cleanup;
    }
    child = fork();
    if (child < 0) {
        perror("dmdt_capture: fork");
        goto cleanup;
    }
    if (child == 0) {
        close(master);
        if (dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0 ||
            dup2(slave, STDERR_FILENO) < 0)
            _exit(126);
        if (slave > STDERR_FILENO)
            close(slave);
        execl(DMDT_PATH, DMDT_PATH, argv[1], (char *)NULL);
        perror("dmdt_capture: exec dmdt");
        _exit(127);
    }
    close(slave);
    slave = -1;
    while (!child_done || !output_done) {
        fd_set reads;
        struct timeval wait_time = {0, 100000};
        int ready;
        if (!child_done) {
            pid_t waited = waitpid(child, &status, WNOHANG);
            if (waited == child)
                child_done = 1;
            else if (waited < 0 && errno != EINTR) {
                perror("dmdt_capture: waitpid");
                goto cleanup;
            }
        }
        if (child_done && output_done)
            break;
        now = monotonic_seconds();
        if (now < 0) {
            perror("dmdt_capture: clock_gettime");
            goto cleanup;
        }
        if (interrupted || now - start >= CAPTURE_TIMEOUT_SECONDS) {
            fprintf(stderr, "dmdt_capture: %s\n", interrupted ? "interrupted" : "timeout");
            result = interrupted ? 128 + interrupted : 124;
            goto cleanup;
        }
        FD_ZERO(&reads);
        if (!output_done)
            FD_SET(master, &reads);
        ready = select(output_done ? 0 : master + 1, &reads, NULL, NULL, &wait_time);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            perror("dmdt_capture: select");
            goto cleanup;
        }
        if (ready > 0) {
            ssize_t length = read(master, buffer, sizeof(buffer));
            size_t offset = 0;
            if (length == 0 || (length < 0 && errno == EIO)) {
                output_done = 1;
                continue;
            }
            if (length < 0) {
                if (errno == EINTR || errno == EAGAIN)
                    continue;
                perror("dmdt_capture: read");
                goto cleanup;
            }
            total += (size_t)length;
            if (total > OUTPUT_LIMIT) {
                fprintf(stderr, "dmdt_capture: output exceeds limit\n");
                goto cleanup;
            }
            while (offset < (size_t)length) {
                ssize_t written = write(STDOUT_FILENO, buffer + offset, (size_t)length - offset);
                if (written < 0 && errno == EINTR && !interrupted)
                    continue;
                if (written <= 0) {
                    perror("dmdt_capture: write");
                    goto cleanup;
                }
                offset += (size_t)written;
            }
        }
    }
    result = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    if (!result && !total) {
        fprintf(stderr, "dmdt_capture: dmdt returned no output even on a PTY\n");
        result = 1;
    }

cleanup:
    if (slave >= 0)
        close(slave);
    if (master >= 0)
        close(master);
    if (child > 0 && !child_done) {
        /* Only this read-only debug client is terminated, never the DM service. */
        kill(child, SIGKILL);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
    }
    return result;
}
