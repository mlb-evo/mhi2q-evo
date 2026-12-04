/* P5092 read-only network samples. Isolated from btstack and receiver loops. */
#ifdef __QNXNTO__
#define _QNX_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <spawn.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static volatile sig_atomic_t stopped;
static void stopping(int sig) {
    (void)sig;
    stopped = 1;
}
static uint64_t now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return 0;
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void query(const char *name, const char *command, uint64_t deadline) {
    int fds[2], status = 0, flags, exited = 0, eof = 0;
    pid_t pid = 0;
    unsigned used = 0;
    char buffer[512];
    uint64_t until = now() + 2000;
    char *argv[] = {(char *)"sh", (char *)"-c", (char *)command, NULL};
    char *env[] = {(char *)"PATH=/mnt/app/armle/usr/sbin:/mnt/app/armle/sbin:/mnt/app/armle/usr/"
                           "bin:/usr/sbin:/usr/bin:/bin:/sbin",
                   NULL};
    fprintf(stdout, "query=%s\n", name);
    if (until > deadline)
        until = deadline;
    if (pipe(fds)) {
        printf("query_error=pipe errno=%d\n", errno);
        return;
    }
    {
        unsigned i;
        for (i = 0; i < 2; i++) {
            if (fds[i] < 3) {
                int moved = fcntl(fds[i], F_DUPFD, 3);
                if (moved < 0)
                    goto end;
                close(fds[i]);
                fds[i] = moved;
            }
            if (fcntl(fds[i], F_SETFD, FD_CLOEXEC) < 0)
                goto end;
        }
    }
    flags = fcntl(fds[0], F_GETFL, 0);
    if (flags < 0 || fcntl(fds[0], F_SETFL, flags | O_NONBLOCK) < 0)
        goto end;
#ifdef __QNXNTO__
    {
        const int map[3] = {-1, fds[1], fds[1]};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        pid = spawn("/bin/sh", 3, map, &inherit, argv, env);
    }
#else
    {
        posix_spawn_file_actions_t a;
        int rc = posix_spawn_file_actions_init(&a);
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&a, fds[1], 1);
            if (!rc)
                rc = posix_spawn_file_actions_adddup2(&a, fds[1], 2);
            if (!rc)
                rc = posix_spawn_file_actions_addclose(&a, fds[0]);
            if (!rc)
                rc = posix_spawn_file_actions_addclose(&a, fds[1]);
            if (!rc)
                rc = posix_spawn(&pid, "/bin/sh", &a, NULL, argv, env);
            posix_spawn_file_actions_destroy(&a);
        }
        if (rc) {
            errno = rc;
            pid = -1;
        }
    }
#endif
    if (pid <= 0) {
        printf("query_error=spawn errno=%d\n", errno);
        pid = 0;
        goto end;
    }
    close(fds[1]);
    fds[1] = -1;
    while (!stopped && now() < until && used < 8192 && !(eof && exited)) {
        ssize_t n = read(fds[0], buffer, sizeof(buffer));
        pid_t got;
        if (n > 0) {
            fwrite(buffer, 1, (size_t)n, stdout);
            used += (unsigned)n;
        } else if (!n)
            eof = 1;
        else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            break;
        if (!exited) {
            got = waitpid(pid, &status, WNOHANG);
            if (got == pid) {
                exited = 1;
                pid = 0;
            } else if (got < 0 && errno != EINTR) {
                pid = 0;
                break;
            }
        }
        if (n <= 0) {
            struct timespec pause = {0, 10000000};
            nanosleep(&pause, NULL);
        }
    }
    printf("\nquery_result=%s bytes=%u child_status=%d\n",
           exited && eof  ? "complete"
           : used >= 8192 ? "truncated"
                          : "timeout_or_interrupted",
           used, status);
end:
    if (pid > 0) {
        kill(pid, SIGKILL);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
    close(fds[0]);
    if (fds[1] >= 0)
        close(fds[1]);
}
/* Passive capture only: no probes, bounded packet count and observer lifetime. */
static pid_t capture_start(void) {
    int fd = -1, err = -1;
    pid_t pid = 0;
    char *args[] = {
        "tcpdump",
        "-n",
        "-p",
        "-i",
        "uap0",
        "-s",
        "512",
        "-c",
        "2000",
        "-w",
        "-",
        "arp or udp port 67 or udp port 68 or udp port 5353 or (tcp and (tcp[13] & 2 != 0))",
        NULL};
    char *env[] = {"PATH=/mnt/app/armle/usr/sbin:/usr/sbin:/bin", NULL};
    fd = open("/tmp/bt_wireless_discovery.pcap", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        goto end;
    err = open("/tmp/bt_wireless_discovery.status", O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (err < 0)
        goto end;
    if (fd < 3) {
        int moved = fcntl(fd, F_DUPFD, 3);
        close(fd);
        fd = moved;
        if (fd < 0)
            goto end;
    }
    if (err < 3) {
        int moved = fcntl(err, F_DUPFD, 3);
        close(err);
        err = moved;
        if (err < 0)
            goto end;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(err, F_SETFD, FD_CLOEXEC) < 0)
        goto end;
#ifdef __QNXNTO__
    {
        const int map[3] = {-1, fd, err};
        struct inheritance inherit;
        memset(&inherit, 0, sizeof(inherit));
        pid = spawn("/mnt/app/armle/usr/sbin/tcpdump", 3, map, &inherit, args, env);
    }
#else
    {
        posix_spawn_file_actions_t a;
        int rc = posix_spawn_file_actions_init(&a);
        if (!rc) {
            rc = posix_spawn_file_actions_adddup2(&a, fd, 1);
            if (!rc)
                rc = posix_spawn_file_actions_adddup2(&a, err, 2);
            if (!rc)
                rc = posix_spawn_file_actions_addclose(&a, fd);
            if (!rc)
                rc = posix_spawn_file_actions_addclose(&a, err);
            if (!rc)
                rc = posix_spawn(&pid, "/mnt/app/armle/usr/sbin/tcpdump", &a, NULL, args, env);
            posix_spawn_file_actions_destroy(&a);
        }
        if (rc) {
            errno = rc;
            pid = -1;
        }
    }
#endif
end:
    printf("capture_started=%d errno=%d\n", pid > 0, pid > 0 ? 0 : errno);
    if (fd >= 0)
        close(fd);
    if (err >= 0)
        close(err);
    return pid > 0 ? pid : 0;
}
static void capture_stop(pid_t pid) {
    unsigned i;
    int status = 0;
    if (pid <= 0)
        return;
    if (waitpid(pid, &status, WNOHANG) == pid) {
        printf("capture_end child_status=%d\n", status);
        return;
    }
    kill(pid, SIGINT);
    for (i = 0; i < 200; i++) {
        pid_t got = waitpid(pid, &status, WNOHANG);
        if (got == pid || (got < 0 && errno == ECHILD)) {
            printf("capture_end child_status=%d\n", status);
            return;
        }
        {
            struct timespec t = {0, 10000000};
            nanosleep(&t, NULL);
        }
    }
    kill(pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    printf("capture_end forced=1 child_status=%d\n", status);
}
int main(int argc, char **argv) {
    uint64_t start, deadline, next;
    unsigned sample = 0, i;
    pid_t capture;
    if (argc != 2 || strlen(argv[1]) != 32)
        return 2;
    for (i = 0; i < 32; i++)
        if (!((argv[1][i] >= '0' && argv[1][i] <= '9') || (argv[1][i] >= 'a' && argv[1][i] <= 'f')))
            return 2;
    signal(SIGTERM, stopping);
    signal(SIGINT, stopping);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IONBF, 0);
    start = now();
    deadline = start + 420000;
    next = start;
    printf("network_observer=v1\ntoken=%s\n", argv[1]);
    capture = capture_start();
    while (!stopped && now() < deadline && sample < 28) {
        if (now() < next) {
            struct timespec pause = {0, 100000000};
            nanosleep(&pause, NULL);
            continue;
        }
        printf("sample=%u elapsed_ms=%llu\n", sample, (unsigned long long)(now() - start));
        query("interface", "exec ifconfig uap0", deadline);
        query("stations", "exec uaputl sta_list", deadline);
        query("arp", "exec arp -an", deadline);
        query("leases",
              "if [ -f /ramdisk/dnsmasq.leases ] && [ ! -L /ramdisk/dnsmasq.leases ]; then exec "
              "cat /ramdisk/dnsmasq.leases; else echo leases_unavailable; fi",
              deadline);
        if (!sample) {
            query("routes", "exec netstat -rn", deadline);
            query("interfaces", "exec ifconfig -a", deadline);
            /* No parameter: documented GET, never load a configuration file.
             * May include a passphrase: keep this output in the private capture. */
            query("ap_live_config", "exec /mnt/app/armle/sbin/uaputl sys_config", deadline);
            query("ap_live_bss", "exec /mnt/app/armle/sbin/uaputl sys_cfg_bss_status", deadline);
        }
        printf("sample_done=%u\n", sample++);
        next = start + (uint64_t)sample * 15000;
    }
    capture_stop(capture);
    printf("network_observer_end samples=%u interrupted=%d\n", sample, (int)stopped);
    return 0;
}
