#ifndef CM_SHARED_SERVICES_H
#define CM_SHARED_SERVICES_H
struct cm_manager;
struct dsicarplay_provider;
struct cm_shared_services;
enum { CM_SHARED_SERVICES_START_TIMEOUT_SECONDS = 15 };
/* Caller initializes manager mutex/condition and exclusively owns its startup.
 * The DSI coordinator starts one Agent and attaches smartphone-app to it.
 * Output remains owned on a failed start if cleanup retained dependencies. */
int cm_shared_services_start(struct cm_manager *, int active, struct cm_shared_services **);
struct dsicarplay_provider *cm_shared_services_provider(const struct cm_shared_services *);
/* After the caller closes its transport, withdraw both services, shut down
 * the Agent, then release both callback contexts. Success clears the caller's
 * pointer. Failure retains native ownership and both contexts until process exit. */
int cm_shared_services_stop(struct cm_shared_services **);
#endif
