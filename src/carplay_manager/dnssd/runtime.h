#ifndef CP_DNSSD_RUNTIME_H
#define CP_DNSSD_RUNTIME_H
#include "abi.h"
#include <stddef.h>
#include <sys/select.h>
#include <sys/types.h>
#define CP_DNSSD_LIBRARY "/mnt/app/armle/usr/lib/libdns_sd.so.1"
#define CP_DNSSD_DAEMON "/mnt/app/armle/usr/sbin/mdnsd"
#define CP_DNSSD_RUNTIME "/var/run/mdnsd"
#define CP_DNSSD_PIDFILE CP_DNSSD_RUNTIME "/mdnsd.pid"
#define CP_DNSSD_SOCKET CP_DNSSD_RUNTIME "/mdnsd"
enum { CP_DNSSD_RUNTIME_MODE = 0777, CP_DNSSD_WAIT_STEP_MS = 100, CP_DNSSD_POST_KILL_STEPS = 2 };
struct cp_dnssd_paths {
    const char *daemon, *runtime, *pidfile, *socket;
};
struct cp_dnssd_daemon {
    pid_t child;
    uint64_t stop_deadline;
    unsigned stopping, kill_sent;
};
struct cp_dnssd_client {
    void *library;
    struct cp_dnssd_api api;
    DNSServiceRef address_ref, service_ref;
    DNSRecordRef record;
    unsigned address_ready, published;
    int error;
};
/* Platform mechanisms only: callers own profile, interface, authorization,
 * retries, publication deadline and session lifetime. Zero-initialize structs. */
int cp_dnssd_txt(unsigned char *, size_t capacity, uint16_t *used, const char *, const char *);
int cp_dnssd_load(struct cp_dnssd_client *, const char *library, unsigned browse_api);
void cp_dnssd_disconnect(struct cp_dnssd_client *);
void cp_dnssd_unload(struct cp_dnssd_client *);
int cp_dnssd_private_fd(const struct cp_dnssd_api *, DNSServiceRef);
/* 1 connected, 0 daemon API unavailable, -1 private-descriptor setup failed. */
int cp_dnssd_connect(struct cp_dnssd_client *);
int cp_dnssd_register_address(struct cp_dnssd_client *, uint32_t interface_index, const char *host,
                              uint16_t type, const void *address, uint16_t bytes,
                              uint32_t ttl_seconds);
int cp_dnssd_register_service(struct cp_dnssd_client *, uint32_t interface_index,
                              const char *instance, const char *type, const char *domain,
                              const char *host, unsigned port, const unsigned char *txt,
                              uint16_t txt_bytes);
int cp_dnssd_select(struct cp_dnssd_client *, fd_set *, int *max_fd);
/* NULL readiness polls the two references without waiting. */
int cp_dnssd_process(struct cp_dnssd_client *, const fd_set *ready);
int cp_dnssd_daemon_ready(const char *socket_path, unsigned wait_ms);
int cp_dnssd_daemon_live(const char *pidfile);
/* Prepares the daemon runtime directory through libc; no shell command.
 * Never signals a borrowed daemon. All daemon-private
 * descriptors are closed by spawn actions; the parent's process group remains. */
int cp_dnssd_daemon_start(struct cp_dnssd_daemon *, const struct cp_dnssd_paths *);
void cp_dnssd_daemon_stop(struct cp_dnssd_daemon *, uint64_t now_ms, unsigned grace_ms);
int cp_dnssd_daemon_reap(struct cp_dnssd_daemon *, uint64_t now_ms);
/* Bounded synchronous bridge for callers whose existing close API is synchronous. */
int cp_dnssd_daemon_finish(struct cp_dnssd_daemon *, unsigned grace_ms);
#endif
