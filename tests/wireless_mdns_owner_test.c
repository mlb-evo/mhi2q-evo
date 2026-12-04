#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static int descriptor[2];
static unsigned forks, signals_sent, mode, reaped, connects, closes;
static int live_foreign, directory_error, chmod_error, signal_error;
static int directory_exists = 1, mkdir_error, directory_not_directory;
static unsigned mkdir_calls;
static int fake_mkdir(const char *path, mode_t permissions) {
    assert(!strcmp(path, "/var/run/mdnsd") && permissions == 0777);
    mkdir_calls++;
    if (mkdir_error) {
        errno = mkdir_error;
        return -1;
    }
    if (directory_exists) {
        errno = EEXIST;
        return -1;
    }
    directory_exists = 1;
    return 0;
}
static int fake_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                      const posix_spawnattr_t *attr, char *const *argv, char *const *env) {
    assert(!strcmp(path, "/mnt/app/armle/usr/sbin/mdnsd") && actions && attr);
    assert(!strcmp(argv[1], "-f") && env && !env[2]);
    forks++;
    reaped = 0;
    *pid = 1234;
    return 0;
}
static int fake_lstat(const char *path, struct stat *st) {
    assert(!strcmp(path, "/var/run/mdnsd"));
    if (directory_error) {
        errno = EROFS;
        return -1;
    }
    memset(st, 0, sizeof(*st));
    assert(directory_exists);
    st->st_mode = directory_not_directory ? S_IFLNK : S_IFDIR;
    return 0;
}
static int fake_chmod(const char *path, mode_t permissions) {
    assert(!strcmp(path, "/var/run/mdnsd") && permissions == 0777);
    if (chmod_error) {
        errno = EACCES;
        return -1;
    }
    return 0;
}
static FILE *fake_fopen(const char *path, const char *access) {
    FILE *file;
    assert(!strcmp(path, "/var/run/mdnsd/mdnsd.pid") && !strcmp(access, "r"));
    if (!live_foreign) {
        return NULL;
    }
    file = tmpfile();
    assert(file);
    fputs("4321\n", file);
    rewind(file);
    return file;
}
static int fake_kill(pid_t pid, int sig) {
    if (sig == 0) {
        assert(pid == 4321);
        return 0;
    }
    if (signal_error) {
        assert(pid == 1234 && (sig == SIGTERM || sig == SIGKILL));
        errno = EPERM;
        return -1;
    }
    assert(pid == 1234 && sig == SIGTERM);
    signals_sent++;
    reaped = 1;
    return 0;
}
static pid_t fake_waitpid(pid_t pid, int *status, int flags) {
    assert(pid == 1234 && flags == WNOHANG);
    (void)status;
    return reaped ? pid : 0;
}
static int fake_nanosleep(const struct timespec *delay, struct timespec *remaining) {
    (void)delay;
    (void)remaining;
    return 0;
}
#define WCP_TEST_LOOPBACK_INFO
#define WCP_TEST_DNSSD_LIBRARY_DEFAULT "unused"
#define posix_spawn fake_spawn
#define mkdir fake_mkdir
#define lstat fake_lstat
#define chmod fake_chmod
#define fopen fake_fopen
#define kill fake_kill
#define waitpid fake_waitpid
#define nanosleep fake_nanosleep
#include "../src/carplay_manager/dnssd/runtime.c"
#include "../src/carplay_manager/wlan/mdns.c"
static int32_t fake_connect(DNSServiceRef *ref) {
    connects++;
    if (!mode) {
        return -65563;
    }
    *ref = (DNSServiceRef)(uintptr_t)1;
    return 0;
}
static void fake_close(DNSServiceRef ref) {
    assert(ref);
    closes++;
}
static int fake_socket(DNSServiceRef ref) {
    assert(ref);
    return descriptor[0];
}
static struct wm_client *client(void) {
    struct wm_client *m = calloc(1, sizeof(*m));
    assert(m);
    m->dns.api.connect = fake_connect;
    m->dns.api.deallocate = fake_close;
    m->dns.api.socket_fd = fake_socket;
    return m;
}
int main(void) {
    assert(!cp_log_start(STDOUT_FILENO, "WR"));
    struct wm_client *m;
    assert(!pipe(descriptor));
    m = client();
    mode = 1;
    wm_tick(m, 0, 0); /* Adopted daemon: no spawn, even without authorization. */
    assert(connects == 1 && !forks);
    wm_close(m);
    assert(closes == 1 && !signals_sent && !mkdir_calls);
    m = client();
    live_foreign = 1;
    assert(start_daemon(m) && !forks && !m->daemon.child && !mkdir_calls);
    live_foreign = 0;
    mkdir_error = EROFS;
    assert(!start_daemon(m) && !forks);
    mkdir_error = 0;
    directory_not_directory = 1;
    assert(!start_daemon(m) && !forks);
    directory_not_directory = 0;
    directory_error = 1;
    assert(!start_daemon(m) && !forks);
    directory_error = 0;
    chmod_error = 1;
    assert(!start_daemon(m) && !forks);
    chmod_error = 0;
    mode = 0;
    directory_exists = 0; /* Clean boot: native startup must create the directory. */
    unsigned before_mkdir = mkdir_calls;
    wm_tick(m, 0, 1);
    assert(forks == 1 && m->daemon.child == 1234 && directory_exists &&
           mkdir_calls == before_mkdir + 1);
    wm_tick(m, 0, 3000);
    assert(forks == 1 && mkdir_calls == before_mkdir + 1);
    reaped = 1;
    wm_tick(m, 0, 6000);
    assert(forks == 2 && m->daemon.child == 1234);
    reaped = 0;
    wm_close(m);
    assert(signals_sent == 1);
    m = client();
    reaped = 0;
    assert(start_daemon(m));
    signal_error = 1;
    wm_close(m); /* Cannot signal child: no unbounded waitpid on a live process. */
    assert(signals_sent == 1);
    close(descriptor[0]);
    close(descriptor[1]);
    puts("DNS-SD adopted/owned daemon, restart, directory failures and cleanup passed");
    cp_log_stop();
    return 0;
}
