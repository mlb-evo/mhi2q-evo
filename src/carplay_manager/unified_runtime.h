#ifndef CARPLAY_MANAGER_RUNTIME_H
#define CARPLAY_MANAGER_RUNTIME_H
#include <signal.h>
struct cm_manager;
/* Process owner for both transports. Default argc=1 preserves SI's USB launch
 * contract while sharing the DSI Agent. Managed launch consumes authenticated
 * SI descriptor before exposing services, then selects its transport. */
int cm_unified_run(struct cm_manager *, int argc, char **argv,
                   int (*usb_supervise)(struct cm_manager *, const volatile sig_atomic_t *),
                   const volatile sig_atomic_t *interrupted, int (*install_handlers)(void));
#endif
